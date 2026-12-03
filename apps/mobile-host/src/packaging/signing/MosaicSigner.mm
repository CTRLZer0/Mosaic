#import "MosaicSigner.h"
#import "MosaicMachO.h"

#import <CommonCrypto/CommonCrypto.h>
#import <mach-o/loader.h>
#import <TargetConditionals.h>

#include <mosaic/platform/Crypto.h>

// ---------------------------------------------------------------------------
// DER helpers (RFC 5652 / X.690)
// ---------------------------------------------------------------------------

static NSData* DERBytes(uint8_t tag, NSData* content) {
    NSMutableData* out = [NSMutableData dataWithCapacity:content.length + 8];
    [out appendBytes:&tag length:1];
    NSUInteger length = content.length;
    if (length < 128) {
        uint8_t lenByte = (uint8_t)length;
        [out appendBytes:&lenByte length:1];
    } else {
        uint8_t bytes[9];
        NSUInteger remaining = length;
        uint8_t count = 0;
        while (remaining > 0) {
            bytes[8 - count] = (uint8_t)(remaining & 0xff);
            remaining >>= 8;
            ++count;
        }
        bytes[8 - count] = 0x80 | count;
        [out appendBytes:bytes + (8 - count) length:count + 1];
    }
    [out appendData:content];
    return out;
}

static NSData* DERInteger(int64_t value) {
    // Minimal positive integer encoding (used for CMS version).
    uint8_t bytes[8];
    size_t count = 0;
    uint64_t remaining = (uint64_t)value;
    while (remaining > 0 && count < 8) {
        bytes[7 - count] = (uint8_t)(remaining & 0xff);
        remaining >>= 8;
        ++count;
    }
    if (count == 0) {
        bytes[7] = 0;
        count = 1;
    }
    NSData* content = [NSData dataWithBytes:bytes + (8 - count) length:count];
    return DERBytes(0x02, content);
}

static NSData* DERSequence(NSArray<NSData*>* elements) {
    NSMutableData* content = [NSMutableData data];
    for (NSData* element in elements) {
        [content appendData:element];
    }
    return DERBytes(0x30, content);
}

static NSData* DERSet(NSArray<NSData*>* elements) {
    NSMutableData* content = [NSMutableData data];
    for (NSData* element in elements) {
        [content appendData:element];
    }
    return DERBytes(0x31, content);
}

static NSData* DEROctets(NSData* data) {
    return DERBytes(0x04, data);
}

static NSData* DERNull() {
    return DERBytes(0x05, NSData.data);
}

static NSData* DERUTCTime(NSDate* date) {
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.locale = [[NSLocale alloc] initWithLocaleIdentifier:@"en_US_POSIX"];
    formatter.dateFormat = @"yyMMddHHmmss'Z'";
    formatter.timeZone = [NSTimeZone timeZoneWithAbbreviation:@"UTC"];
    NSString* string = [formatter stringFromDate:date];
    return DERBytes(0x17, [string dataUsingEncoding:NSASCIIStringEncoding]);
}

static NSData* DERObjectIdentifier(uint8_t const* bytes, NSUInteger length) {
    return DERBytes(0x06, [NSData dataWithBytes:bytes length:length]);
}

static NSData* DERAttribute(NSData* oid, NSData* value) {
    return DERSequence(@[ oid, DERSet(@[ value ]) ]);
}

static NSData* OIDData() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x01};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

static NSData* OIDSignedData() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

// ---------------------------------------------------------------------------
// Tiny DER reader (certificate subject walk for the Team ID)
// ---------------------------------------------------------------------------

/// Reads one DER TLV. Returns NO on malformed input.
static BOOL DERReadTLV(const uint8_t* bytes, NSUInteger length, NSUInteger* offset,
                       uint8_t* tag, const uint8_t** value, NSUInteger* valueLength) {
    if (*offset >= length) {
        return NO;
    }
    uint8_t t = bytes[*offset];
    *offset += 1;
    if (*offset >= length) {
        return NO;
    }
    uint8_t l = bytes[*offset];
    *offset += 1;
    NSUInteger vlen;
    if (l < 0x80) {
        vlen = l;
    } else {
        NSUInteger count = l & 0x7f;
        if (count == 0 || count > 4 || *offset + count > length) {
            return NO;
        }
        vlen = 0;
        for (NSUInteger i = 0; i < count; ++i) {
            vlen = (vlen << 8) | bytes[*offset + i];
        }
        *offset += count;
    }
    if (*offset + vlen > length) {
        return NO;
    }
    *tag = t;
    *value = bytes + *offset;
    *valueLength = vlen;
    *offset += vlen;
    return YES;
}

/// Walks the subject Name of a certificate and returns the value of the first
/// attribute with the given OID (e.g. 2.5.4.11 = organizationalUnitName = the
/// Apple Team ID). Works on iOS and macOS without SecCertificateCopyValues
/// (which is __IPHONE_NA).
static NSString* CertificateSubjectValueForOID(SecCertificateRef certificate,
                                               NSString* targetOID) {
    CFDataRef data = SecCertificateCopyData(certificate);
    if (data == NULL) {
        return nil;
    }
    NSData* der = CFBridgingRelease(data);
    const uint8_t* bytes = (const uint8_t*)der.bytes;
    NSUInteger length = der.length;
    NSUInteger off = 0;
    uint8_t tag = 0;
    const uint8_t* value = NULL;
    NSUInteger valueLength = 0;

    // Certificate ::= SEQUENCE { tbsCertificate, ... }
    if (!DERReadTLV(bytes, length, &off, &tag, &value, &valueLength) ||
        tag != 0x30) {
        return nil;
    }
    NSUInteger tbsEnd = off;

    // tbsCertificate ::= SEQUENCE { version [0], serialNumber, signature,
    //                              issuer, validity, subject, ... }
    NSUInteger c = value - bytes;
    if (!DERReadTLV(bytes, tbsEnd, &c, &tag, &value, &valueLength) || tag != 0x30) {
        return nil;
    }
    NSUInteger tbsContentEnd = c;
    NSUInteger s = value - bytes;
    uint8_t st = 0;
    const uint8_t* sv = NULL;
    NSUInteger svLen = 0;
    // version [0] (or serialNumber if version is absent)
    if (!DERReadTLV(bytes, tbsContentEnd, &s, &st, &sv, &svLen)) {
        return nil;
    }
    if (st == 0xa0) {  // explicit version -> skip, next is serialNumber
        if (!DERReadTLV(bytes, tbsContentEnd, &s, &st, &sv, &svLen)) {
            return nil;
        }
    }
    // serialNumber, signature, issuer, validity
    for (int i = 0; i < 4; ++i) {
        if (!DERReadTLV(bytes, tbsContentEnd, &s, &st, &sv, &svLen)) {
            return nil;
        }
    }
    // subject ::= Name (SEQUENCE OF RDN, each a SET OF AttributeTypeAndValue)
    if (st != 0x30) {
        return nil;
    }
    NSUInteger subjectEnd = s;
    NSUInteger r = sv - bytes;
    while (r < subjectEnd) {
        uint8_t rt = 0;
        const uint8_t* rv = NULL;
        NSUInteger rvLen = 0;
        if (!DERReadTLV(bytes, subjectEnd, &r, &rt, &rv, &rvLen) || rt != 0x31) {
            break;  // malformed RDN
        }
        // RDN ::= SET OF AttributeTypeAndValue (usually exactly one)
        NSUInteger setEnd = r;
        NSUInteger a = rv - bytes;
        while (a < setEnd) {
            uint8_t at = 0;
            const uint8_t* av = NULL;
            NSUInteger avLen = 0;
            if (!DERReadTLV(bytes, setEnd, &a, &at, &av, &avLen) || at != 0x30) {
                break;
            }
            // AttributeTypeAndValue ::= SEQUENCE { type OID, value }
            NSUInteger atvEnd = a;
            NSUInteger o = av - bytes;
            uint8_t ot = 0;
            const uint8_t* ov = NULL;
            NSUInteger ovLen = 0;
            if (!DERReadTLV(bytes, atvEnd, &o, &ot, &ov, &ovLen) || ot != 0x06) {
                break;
            }
            // Build the dotted OID string from the DER OID bytes.
            NSMutableArray* components = [NSMutableArray array];
            if (ovLen >= 1) {
                [components addObject:@(ov[0] / 40)];
                [components addObject:@(ov[0] % 40)];
                uint64_t running = 0;
                for (NSUInteger i = 1; i < ovLen; ++i) {
                    running = (running << 7) | (ov[i] & 0x7f);
                    if ((ov[i] & 0x80) == 0) {
                        [components addObject:@(running)];
                        running = 0;
                    }
                }
            }
            NSString* dotted = [components componentsJoinedByString:@"."];
            if ([dotted isEqualToString:targetOID]) {
                uint8_t vt = 0;
                const uint8_t* vv = NULL;
                NSUInteger vvLen = 0;
                if (DERReadTLV(bytes, atvEnd, &o, &vt, &vv, &vvLen)) {
                    // PrintableString / UTF8String / IA5String
                    if (vt == 0x0c || vt == 0x13 || vt == 0x16) {
                        return [[NSString alloc] initWithBytes:vv length:vvLen
                                                      encoding:NSUTF8StringEncoding];
                    }
                }
            }
        }
    }
    return nil;
}

static NSData* OIDContentType() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x03};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

static NSData* OIDMessageDigest() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x04};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

static NSData* OIDSigningTime() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x05};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

static NSData* OIDSHA256() {
    static const uint8_t bytes[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

static NSData* OIDSHA256WithRSA() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

static NSData* OIDECDSASHA256() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

// 1.2.840.113635.100.9.1 — cdhashes plist attribute.
static NSData* OIDAppleCDHashesPlist() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x63, 0x64, 0x09, 0x01};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

// 1.2.840.113635.100.9.2 — cdhash attribute.
static NSData* OIDAppleCDHash() {
    static const uint8_t bytes[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x63, 0x64, 0x09, 0x02};
    return DERObjectIdentifier(bytes, sizeof(bytes));
}

static NSData* SHA256Data(NSData* data) {
    const auto bytes = std::span<const uint8_t>(
        static_cast<const uint8_t*>(data.bytes), static_cast<size_t>(data.length));
    const auto digest = mosaic::platform::sha256(bytes);
    return [NSData dataWithBytes:digest.data() length:digest.size()];
}

static NSData* SHA1Data(NSData* data) {
    const auto bytes = std::span<const uint8_t>(
        static_cast<const uint8_t*>(data.bytes), static_cast<size_t>(data.length));
    const auto digest = mosaic::platform::sha1(bytes);
    return [NSData dataWithBytes:digest.data() length:digest.size()];
}

static NSData* CodeDirectoryHash(NSData* codeDirectory) {
    NSData* sha256 = SHA256Data(codeDirectory);
    return [sha256 subdataWithRange:NSMakeRange(0, CC_SHA1_DIGEST_LENGTH)];
}

static NSData* EmptyHash(NSUInteger length) {
    return [NSData dataWithBytes:[NSMutableData dataWithLength:length].bytes length:length];
}

// ---------------------------------------------------------------------------
// Certificate parsing
// ---------------------------------------------------------------------------

typedef struct {
    uint8_t tag;
    NSRange value;  // value bytes only
    NSRange tlv;    // tag + length + value
} MOSAICTLV;

static BOOL ReadTLV(const uint8_t* bytes, NSUInteger length, NSUInteger* offset,
                    MOSAICTLV* tlv) {
    NSUInteger start = *offset;
    if (*offset >= length) {
        return NO;
    }
    uint8_t t = bytes[*offset];
    *offset += 1;
    if (*offset >= length) {
        return NO;
    }
    uint8_t lenByte = bytes[*offset];
    *offset += 1;
    NSUInteger valueLength;
    if (lenByte < 0x80) {
        valueLength = lenByte;
    } else {
        NSUInteger count = lenByte & 0x7f;
        if (count == 0 || count > 4 || *offset + count > length) {
            return NO;
        }
        valueLength = 0;
        for (NSUInteger i = 0; i < count; ++i) {
            valueLength = (valueLength << 8) | bytes[*offset + i];
        }
        *offset += count;
    }
    if (*offset + valueLength > length) {
        return NO;
    }
    tlv->tag = t;
    tlv->value.location = *offset;
    tlv->value.length = valueLength;
    tlv->tlv.location = start;
    tlv->tlv.length = *offset + valueLength - start;
    *offset += valueLength;
    return YES;
}

static BOOL ParseIssuerAndSerial(NSData* certificateDER, NSData** issuerOut,
                                 NSData** serialOut) {
    const uint8_t* bytes = (const uint8_t*)certificateDER.bytes;
    NSUInteger length = certificateDER.length;
    NSUInteger offset = 0;
    MOSAICTLV tlv;

    // Certificate ::= SEQUENCE { tbsCertificate, signatureAlgorithm, signatureValue }
    if (!ReadTLV(bytes, length, &offset, &tlv) || tlv.tag != 0x30) {
        return NO;
    }
    // tbsCertificate ::= SEQUENCE { ... }
    NSUInteger tbsEnd = tlv.value.location + tlv.value.length;
    NSUInteger cursor = tlv.value.location;
    if (!ReadTLV(bytes, tbsEnd, &cursor, &tlv) || tlv.tag != 0x30) {
        return NO;
    }
    // Walk the children inside the tbsCertificate value.
    cursor = tlv.value.location;
    // Optional [0] EXPLICIT Version.
    if (!ReadTLV(bytes, tbsEnd, &cursor, &tlv)) {
        return NO;
    }
    if (tlv.tag == 0xa0) {
        if (!ReadTLV(bytes, tbsEnd, &cursor, &tlv)) {
            return NO;
        }
    }
    // serialNumber CertificateSerialNumber (raw TLV).
    if (tlv.tag != 0x02) {
        return NO;
    }
    *serialOut = [certificateDER subdataWithRange:tlv.tlv];

    // signature AlgorithmIdentifier (SEQUENCE).
    if (!ReadTLV(bytes, tbsEnd, &cursor, &tlv) || tlv.tag != 0x30) {
        return NO;
    }
    // issuer Name (raw TLV).
    if (!ReadTLV(bytes, tbsEnd, &cursor, &tlv) || tlv.tag != 0x30) {
        return NO;
    }
    *issuerOut = [certificateDER subdataWithRange:tlv.tlv];
    return YES;
}

static NSError* SignerError(NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.signer" code:1 userInfo:@{
        NSLocalizedDescriptionKey : message
    }];
}

static NSString* PKCS12FailureReason(OSStatus status) {
    switch (status) {
        case errSecAuthFailed:
            return @"la password non corrisponde al file .p12.";
        case errSecDecode:
            return @"il formato PKCS#12 non è riconosciuto o il file è corrotto. "
                   @"Ri-esporta il certificato con crittografia legacy "
                   @"(PBE-SHA1-3DES / MAC SHA-1) e riprova.";
        default:
            return [NSString stringWithFormat:@"errore Security %d.", (int)status];
    }
}

// ---------------------------------------------------------------------------
// Runner entitlements
// ---------------------------------------------------------------------------

static uint32_t ReadBigEndianUInt32(const uint8_t* bytes) {
    uint32_t value = 0;
    memcpy(&value, bytes, sizeof(value));
    return CFSwapInt32BigToHost(value);
}

/// Returns one complete blob from an embedded-signature superblob. The blob
/// includes its magic and length header because CodeDirectory special slots
/// hash the complete blob, not just its payload.
static NSData* CodeSignatureSlot(NSData* executable, uint32_t requestedType,
                                 uint32_t expectedMagic, NSError** error) {
    NSError* parseError = nil;
    MOSAICMachOInfo* info = MOSAICParseMachO(executable, &parseError);
    if (info == nil) {
        if (error != nullptr) {
            *error = parseError;
        }
        return nil;
    }
    if (info.codeSignatureDataSize < 12 ||
        info.codeSignatureDataOffset > executable.length ||
        info.codeSignatureDataSize > executable.length - info.codeSignatureDataOffset) {
        if (error != nullptr) {
            *error = SignerError(@"Firma del runner assente o troncata.");
        }
        return nil;
    }

    NSData* signature = [executable subdataWithRange:NSMakeRange(
        (NSUInteger)info.codeSignatureDataOffset,
        (NSUInteger)info.codeSignatureDataSize)];
    const uint8_t* bytes = (const uint8_t*)signature.bytes;
    if (ReadBigEndianUInt32(bytes) != 0xfade0cc0) {
        if (error != nullptr) {
            *error = SignerError(@"Superblob del runner non valido.");
        }
        return nil;
    }
    const uint32_t superblobLength = ReadBigEndianUInt32(bytes + 4);
    const uint32_t count = ReadBigEndianUInt32(bytes + 8);
    if (superblobLength < 12 || superblobLength > signature.length ||
        count > (superblobLength - 12) / 8) {
        if (error != nullptr) {
            *error = SignerError(@"Indice della firma del runner non valido.");
        }
        return nil;
    }

    for (uint32_t index = 0; index < count; ++index) {
        const uint8_t* entry = bytes + 12 + index * 8;
        if (ReadBigEndianUInt32(entry) != requestedType) {
            continue;
        }
        const uint32_t offset = ReadBigEndianUInt32(entry + 4);
        if (offset > superblobLength || superblobLength - offset < 8) {
            break;
        }
        const uint32_t magic = ReadBigEndianUInt32(bytes + offset);
        const uint32_t length = ReadBigEndianUInt32(bytes + offset + 4);
        if (magic != expectedMagic || length < 8 || length > superblobLength - offset) {
            break;
        }
        return [signature subdataWithRange:NSMakeRange(offset, length)];
    }

    if (error != nullptr) {
        *error = SignerError([NSString stringWithFormat:
            @"La firma del runner non contiene lo slot entitlement %u.", requestedType]);
    }
    return nil;
}

/// Uses the entitlement blobs produced by Apple's own codesign invocation for
/// the exact generation-bound slot extension. This keeps both the XML and DER
/// representations, including the application identifier, byte-for-byte
/// aligned with the provisioning profile installed on the device.
static NSString* RunnerExecutablePathForIdentifier(NSString* runnerExtensionIdentifier,
                                                   NSError** error) {
    NSString* executablePath =
        NSProcessInfo.processInfo.environment[@"MOSAIC_RUNNER_EXECUTABLE"];

#if TARGET_OS_IOS
    if (runnerExtensionIdentifier.length == 0) {
        if (error != nullptr) {
            *error = SignerError(@"Identificativo dello slot runner mancante.");
        }
        return nil;
    }

    if (executablePath.length > 0) {
        NSString* extensionPath = [executablePath stringByDeletingLastPathComponent];
        NSBundle* extensionBundle = [NSBundle bundleWithPath:extensionPath];
        if (![extensionBundle.bundleIdentifier isEqualToString:runnerExtensionIdentifier]) {
            if (error != nullptr) {
                *error = SignerError([NSString stringWithFormat:
                    @"L'eseguibile runner non appartiene allo slot richiesto %@.",
                    runnerExtensionIdentifier]);
            }
            return nil;
        }
        executablePath = extensionBundle.executablePath;
    } else {
        NSString* plugInsPath = NSBundle.mainBundle.builtInPlugInsPath;
        NSArray<NSString*>* entries = plugInsPath.length > 0
            ? [NSFileManager.defaultManager contentsOfDirectoryAtPath:plugInsPath error:nil]
            : @[];
        for (NSString* entry in entries) {
            if (![entry.pathExtension.lowercaseString isEqualToString:@"appex"]) continue;
            NSString* extensionPath = [plugInsPath stringByAppendingPathComponent:entry];
            NSBundle* extensionBundle = [NSBundle bundleWithPath:extensionPath];
            if ([extensionBundle.bundleIdentifier isEqualToString:runnerExtensionIdentifier]) {
                executablePath = extensionBundle.executablePath;
                break;
            }
        }
    }
#else
    (void)runnerExtensionIdentifier;
    (void)error;
#endif

    return executablePath;
}

static BOOL LoadRunnerEntitlements(NSString* runnerExtensionIdentifier,
                                   NSData** xmlEntitlements,
                                   NSData** derEntitlements, NSError** error) {
    NSString* executablePath = RunnerExecutablePathForIdentifier(
        runnerExtensionIdentifier, error);

    NSData* executable = executablePath.length > 0
        ? [NSData dataWithContentsOfFile:executablePath
                                options:NSDataReadingMappedIfSafe error:error]
        : nil;
    if (executable == nil) {
#if TARGET_OS_IOS
        if (error != nullptr && *error == nil) {
            *error = SignerError(@"Runner AOT firmato non trovato nel bundle.");
        }
        return NO;
#else
        // Command-line signing tests can still exercise unsigned metadata by
        // omitting MOSAIC_RUNNER_EXECUTABLE.
        *xmlEntitlements = nil;
        *derEntitlements = nil;
        return YES;
#endif
    }

    NSError* innerError = nil;
    NSData* xml = CodeSignatureSlot(executable, 5, 0xfade7171, &innerError);
    NSData* der = xml != nil
        ? CodeSignatureSlot(executable, 7, 0xfade7172, &innerError)
        : nil;
    if (xml == nil || der == nil) {
        if (error != nullptr) {
            *error = innerError;
        }
        return NO;
    }
    *xmlEntitlements = xml;
    *derEntitlements = der;
    return YES;
}

// ---------------------------------------------------------------------------
// Requirements blob (matches ZSign's SlotBuildRequirements)
// ---------------------------------------------------------------------------

static NSData* PaddedString(NSString* string) {
    NSData* data = [string dataUsingEncoding:NSUTF8StringEncoding];
    NSUInteger padding = (4 - data.length % 4) % 4;
    NSMutableData* padded = [data mutableCopy];
    [padded appendData:[NSMutableData dataWithLength:padding]];
    return padded;
}

static NSData* BuildRequirementsBlob(NSString* bundleId, NSString* subjectCN) {
    static const uint8_t magic1[] = {0xfa, 0xde, 0x0c, 0x01};
    static const uint8_t pack1[] = {0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x03,
                                    0x00, 0x00, 0x00, 0x14};
    static const uint8_t magic2[] = {0xfa, 0xde, 0x0c, 0x00};
    static const uint8_t pack2[] = {0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06,
                                    0x00, 0x00, 0x00, 0x02};
    static const uint8_t pack3[] = {
        0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x06,
        0x00, 0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0a,
        's', 'u', 'b', 'j', 'e', 'c', 't', '.', 'C', 'N', 0x00, 0x00, 0x00, 0x00,
        0x00, 0x01};
    static const uint8_t pack4[] = {
        0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0a,
        0x2a, 0x86, 0x48, 0x86, 0xf7, 0x63, 0x64, 0x06, 0x02, 0x01, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

    if (bundleId.length == 0 || subjectCN.length == 0) {
        // ldid-style empty requirements.
        uint8_t ldid[] = {0xfa, 0xde, 0x0c, 0x01, 0x00, 0x00, 0x00, 0x0c,
                          0x00, 0x00, 0x00, 0x00};
        return [NSData dataWithBytes:ldid length:sizeof(ldid)];
    }

    NSData* paddedBundleId = PaddedString(bundleId);
    NSData* paddedSubjectCN = PaddedString(subjectCN);

    uint32_t length2 = 0;
    length2 += 4 + 4 + (uint32_t)sizeof(pack2);          // magic2, len2, pack2
    length2 += 4 + (uint32_t)paddedBundleId.length;      // bundleIdLen + id
    length2 += (uint32_t)sizeof(pack3);
    length2 += 4 + (uint32_t)paddedSubjectCN.length;     // CNLen + CN
    length2 += (uint32_t)sizeof(pack4);

    uint32_t length1 = 0;
    length1 += 4 + 4 + (uint32_t)sizeof(pack1);          // magic1, len1, pack1
    length1 += length2;

    NSMutableData* blob = [NSMutableData data];
    [blob appendBytes:magic1 length:sizeof(magic1)];
    uint32_t be1 = CFSwapInt32HostToBig(length1);
    [blob appendBytes:&be1 length:4];
    [blob appendBytes:pack1 length:sizeof(pack1)];
    [blob appendBytes:magic2 length:sizeof(magic2)];
    uint32_t be2 = CFSwapInt32HostToBig(length2);
    [blob appendBytes:&be2 length:4];
    [blob appendBytes:pack2 length:sizeof(pack2)];
    uint32_t bundleIdLength = CFSwapInt32HostToBig((uint32_t)bundleId.length);
    [blob appendBytes:&bundleIdLength length:4];
    [blob appendData:paddedBundleId];
    [blob appendBytes:pack3 length:sizeof(pack3)];
    uint32_t subjectCNLength = CFSwapInt32HostToBig((uint32_t)subjectCN.length);
    [blob appendBytes:&subjectCNLength length:4];
    [blob appendData:paddedSubjectCN];
    [blob appendBytes:pack4 length:sizeof(pack4)];
    return blob;
}

// ---------------------------------------------------------------------------
// Code directory (matches ZSign's SlotBuildCodeDirectory, version 0x20400)
// ---------------------------------------------------------------------------

static NSData* BuildCodeDirectory(NSData* codeBytes, uint64_t codeLimit,
                                  uint8_t hashSize, uint8_t hashType,
                                  NSArray<NSData*>* specialHashes,
                                  NSString* bundleId, NSString* teamId,
                                  uint64_t execSegLimit, uint64_t execSegFlags) {
    const uint32_t headerLength = 88;
    NSData* bundleIdData = [bundleId dataUsingEncoding:NSUTF8StringEncoding];
    NSData* teamIdData = [teamId dataUsingEncoding:NSUTF8StringEncoding];
    const uint32_t bundleIdBytes = (uint32_t)bundleIdData.length + 1;
    const uint32_t teamIdBytes = teamIdData.length > 0 ? (uint32_t)teamIdData.length + 1 : 0;
    const uint32_t nSpecialSlots = (uint32_t)specialHashes.count;
    // arm64 iOS uses 16 KiB code-signing pages. A 4 KiB CodeDirectory can be
    // verified by macOS' `codesign`, but AMFI rejects it when dyld maps the
    // generated library on current iOS devices.
    const uint32_t pageSize = 16384;
    const uint32_t nCodeSlots = (uint32_t)((codeLimit + pageSize - 1) / pageSize);

    NSMutableData* specialData = [NSMutableData data];
    for (NSData* hash in specialHashes) {
        [specialData appendData:hash];
    }

    uint32_t identOffset = headerLength;
    uint32_t teamOffset = 0;
    uint32_t hashOffset = headerLength + bundleIdBytes;
    if (teamIdBytes > 0) {
        teamOffset = hashOffset;
        hashOffset += teamIdBytes;
    }
    hashOffset += specialData.length;

    NSMutableData* cd = [NSMutableData dataWithCapacity:hashOffset + nCodeSlots * hashSize];
    uint32_t value;

    value = CFSwapInt32HostToBig(0xfade0c02);
    [cd appendBytes:&value length:4];          // magic
    value = 0;
    [cd appendBytes:&value length:4];          // length placeholder (patched below)
    value = CFSwapInt32HostToBig(0x20400);
    [cd appendBytes:&value length:4];          // version
    value = 0;
    [cd appendBytes:&value length:4];          // flags
    value = CFSwapInt32HostToBig(hashOffset);
    [cd appendBytes:&value length:4];          // hashOffset
    value = CFSwapInt32HostToBig(identOffset);
    [cd appendBytes:&value length:4];          // identOffset
    value = CFSwapInt32HostToBig(nSpecialSlots);
    [cd appendBytes:&value length:4];          // nSpecialSlots
    value = CFSwapInt32HostToBig(nCodeSlots);
    [cd appendBytes:&value length:4];          // nCodeSlots
    value = CFSwapInt32HostToBig((uint32_t)codeLimit);
    [cd appendBytes:&value length:4];          // codeLimit
    uint8_t hashSizeByte = hashSize;
    [cd appendBytes:&hashSizeByte length:1];   // hashSize
    uint8_t hashTypeByte = hashType;
    [cd appendBytes:&hashTypeByte length:1];   // hashType
    uint8_t platformByte = 0;
    [cd appendBytes:&platformByte length:1];   // platform
    uint8_t pageSizeByte = 14;
    [cd appendBytes:&pageSizeByte length:1];   // pageSize (2^14 = 16384)
    value = 0;
    [cd appendBytes:&value length:4];          // spare2
    [cd appendBytes:&value length:4];          // scatterOffset
    value = CFSwapInt32HostToBig(teamOffset);
    [cd appendBytes:&value length:4];          // teamOffset
    value = 0;
    [cd appendBytes:&value length:4];          // spare3
    uint64_t value64 = 0;
    [cd appendBytes:&value64 length:8];        // codeLimit64 (0, matches ZSign)
    [cd appendBytes:&value64 length:8];        // execSegBase
    value64 = CFSwapInt64HostToBig(execSegLimit);
    [cd appendBytes:&value64 length:8];        // execSegLimit
    value64 = CFSwapInt64HostToBig(execSegFlags);
    [cd appendBytes:&value64 length:8];        // execSegFlags

    [cd appendData:bundleIdData];
    uint8_t nul = 0;
    [cd appendBytes:&nul length:1];
    if (teamIdBytes > 0) {
        [cd appendData:teamIdData];
        [cd appendBytes:&nul length:1];
    }
    [cd appendData:specialData];

    // Code page hashes.
    const uint8_t* code = (const uint8_t*)codeBytes.bytes;
    for (uint32_t i = 0; i < nCodeSlots; ++i) {
        NSUInteger offset = (NSUInteger)i * pageSize;
        NSUInteger length = MIN((NSUInteger)pageSize, (NSUInteger)(codeLimit - offset));
        const uint8_t* page = code + offset;
        NSData* hash;
        if (hashType == 1) {
            uint8_t digest[CC_SHA1_DIGEST_LENGTH];
            CC_SHA1(page, (CC_LONG)length, digest);
            hash = [NSData dataWithBytes:digest length:CC_SHA1_DIGEST_LENGTH];
        } else {
            uint8_t digest[CC_SHA256_DIGEST_LENGTH];
            CC_SHA256(page, (CC_LONG)length, digest);
            hash = [NSData dataWithBytes:digest length:CC_SHA256_DIGEST_LENGTH];
        }
        [cd appendData:hash];
    }

    // Patch the length field.
    uint32_t totalLength = CFSwapInt32HostToBig((uint32_t)cd.length);
    memcpy((uint8_t*)cd.mutableBytes + 4, &totalLength, 4);
    return cd;
}

// ---------------------------------------------------------------------------
// CMS (matches ZSign's GenerateCMS structure; crypto via Security framework)
// ---------------------------------------------------------------------------

static NSData* ECWrapperFromRawSignature(NSData* raw, NSData** errorOut) {
    (void)errorOut;
    // SecKey returns raw r || s; CMS needs DER SEQUENCE { INTEGER r, INTEGER s }.
    if (raw.length % 2 != 0) {
        return nil;
    }
    NSUInteger half = raw.length / 2;
    const uint8_t* bytes = (const uint8_t*)raw.bytes;
    NSMutableArray* integers = [NSMutableArray array];
    for (NSUInteger i = 0; i < 2; ++i) {
        const uint8_t* part = bytes + i * half;
        NSUInteger start = 0;
        while (start < half && part[start] == 0) {
            ++start;
        }
        NSUInteger contentLength = half - start;
        if (contentLength == 0) {
            contentLength = 1;
            start = half - 1;
        }
        BOOL needPad = (part[start] & 0x80) != 0;
        NSMutableData* content = [NSMutableData data];
        if (needPad) {
            uint8_t zero = 0;
            [content appendBytes:&zero length:1];
        }
        [content appendBytes:part + start length:contentLength];
        [integers addObject:DERBytes(0x02, content)];
    }
    return DERSequence(integers);
}

static NSData* BuildCMS(NSData* signedContent, NSData* alternateCodeDirectory,
                        MOSAICSigningIdentity* identity, NSError** error) {
    SecCertificateRef certificate = NULL;
    SecKeyRef privateKey = NULL;
    OSStatus status = SecIdentityCopyCertificate(identity.identity, &certificate);
    if (status != errSecSuccess) {
        if (error != nullptr) {
            *error = SignerError(@"Impossibile ottenere il certificato dall'identità.");
        }
        return nil;
    }
    status = SecIdentityCopyPrivateKey(identity.identity, &privateKey);
    if (status != errSecSuccess) {
        if (error != nullptr) {
            *error = SignerError(@"Impossibile ottenere la chiave privata dall'identità.");
        }
        CFRelease(certificate);
        return nil;
    }

    NSData* certificateDER = CFBridgingRelease(SecCertificateCopyData(certificate));

    // Issuer + serial from the certificate (for the SignerInfo sid).
    NSData* issuer = nil;
    NSData* serial = nil;
    if (!ParseIssuerAndSerial(certificateDER, &issuer, &serial)) {
        if (error != nullptr) {
            *error = SignerError(@"Certificato non valido: impossibile leggere issuer e serial.");
        }
        CFRelease(certificate);
        CFRelease(privateKey);
        return nil;
    }

    // cdhashes plist (Apple attribute 1.2.840.113635.100.9.1).
    NSData* strongestCodeDirectory = alternateCodeDirectory != nil
        ? alternateCodeDirectory : signedContent;
    NSArray<NSData*>* codeDirectoryHashes = alternateCodeDirectory != nil
        ? @[ SHA1Data(signedContent), CodeDirectoryHash(alternateCodeDirectory) ]
        : @[ CodeDirectoryHash(signedContent) ];
    NSDictionary* hashes = @{ @"cdhashes" : codeDirectoryHashes };
    NSData* cdhashesPlist = [NSPropertyListSerialization
        dataWithPropertyList:hashes
                      format:NSPropertyListXMLFormat_v1_0
                     options:0
                       error:nil];
    if (cdhashesPlist == nil) {
        if (error != nullptr) {
            *error = SignerError(@"Impossibile serializzare cdhashes.");
        }
        CFRelease(certificate);
        CFRelease(privateKey);
        return nil;
    }

    // cdhash attribute (1.2.840.113635.100.9.2): the strongest full digest is
    // stored as raw bytes. The plist attribute above uses the 20-byte cdhash.
    NSData* sha256OfAlternate = SHA256Data(strongestCodeDirectory);
    NSData* cdhashValue = DERSequence(@[ OIDSHA256(), DEROctets(sha256OfAlternate) ]);

    // Signed attributes (content-type, message-digest, signing-time, cdhashes,
    // cdhash). DER SET OF requires sorting; build each attribute, sort, wrap.
    NSData* contentTypeAttr = DERAttribute(OIDContentType(), OIDData());
    NSData* messageDigestAttr =
        DERAttribute(OIDMessageDigest(), DEROctets(SHA256Data(signedContent)));
    NSData* signingTimeAttr = DERAttribute(OIDSigningTime(), DERUTCTime([NSDate date]));
    NSData* cdhashesAttr = DERAttribute(OIDAppleCDHashesPlist(), DEROctets(cdhashesPlist));
    NSData* cdhashAttr = DERAttribute(OIDAppleCDHash(), cdhashValue);

    NSArray* attributes = @[ contentTypeAttr, messageDigestAttr, signingTimeAttr,
                             cdhashesAttr, cdhashAttr ];
    NSArray* sortedAttributes =
        [attributes sortedArrayUsingComparator:^NSComparisonResult(NSData* a, NSData* b) {
            NSUInteger common = MIN(a.length, b.length);
            int result = memcmp(a.bytes, b.bytes, common);
            if (result != 0) {
                return result < 0 ? NSOrderedAscending : NSOrderedDescending;
            }
            return a.length < b.length ? NSOrderedAscending
                                       : (a.length > b.length ? NSOrderedDescending
                                                              : NSOrderedSame);
        }];
    NSMutableData* signedAttrsContent = [NSMutableData data];
    for (NSData* attribute in sortedAttributes) {
        [signedAttrsContent appendData:attribute];
    }
    // Signature input: DER SET OF with explicit tag 0x31.
    NSData* signatureInput = DERBytes(0x31, signedAttrsContent);

    // Determine the key algorithm and sign.
    NSDictionary* keyAttributes =
        CFBridgingRelease(SecKeyCopyAttributes(privateKey));
    NSString* keyType = keyAttributes[(__bridge NSString*)kSecAttrKeyType];
    BOOL isRSA = [keyType isEqualToString:(__bridge NSString*)kSecAttrKeyTypeRSA];

    SecKeyAlgorithm algorithm = isRSA
        ? kSecKeyAlgorithmRSASignatureMessagePKCS1v15SHA256
        : kSecKeyAlgorithmECDSASignatureMessageX962SHA256;
    CFErrorRef signError = NULL;
    NSData* rawSignature =
        CFBridgingRelease(SecKeyCreateSignature(privateKey, algorithm,
                                                (__bridge CFDataRef)signatureInput,
                                                &signError));
    if (rawSignature == nil) {
        if (error != nullptr) {
            *error = SignerError(
                [NSString stringWithFormat:@"Firma CMS fallita: %@", signError]);
        }
        if (signError != NULL) {
            CFRelease(signError);
        }
        CFRelease(certificate);
        CFRelease(privateKey);
        return nil;
    }
    if (signError != NULL) {
        CFRelease(signError);
    }

    NSData* signature = isRSA ? rawSignature
                              : ECWrapperFromRawSignature(rawSignature, NULL);
    if (signature == nil) {
        if (error != nullptr) {
            *error = SignerError(@"Firma ECDSA non valida.");
        }
        CFRelease(certificate);
        CFRelease(privateKey);
        return nil;
    }

    // SignerInfo (version 1, issuerAndSerialNumber).
    NSData* issuerAndSerial = DERSequence(@[ issuer, serial ]);
    NSData* digestAlgorithm = DERSequence(@[ OIDSHA256(), DERNull() ]);
    NSData* signedAttrsEncoded = DERBytes(0xa0, signedAttrsContent);  // [0] IMPLICIT
    NSData* signatureAlgorithm = isRSA
        ? DERSequence(@[ OIDSHA256WithRSA(), DERNull() ])
        : DERSequence(@[ OIDECDSASHA256() ]);
    NSData* signerInfo = DERSequence(@[
        DERInteger(1), issuerAndSerial, digestAlgorithm, signedAttrsEncoded,
        signatureAlgorithm, DEROctets(signature)
    ]);

    // SignedData.
    NSMutableArray<NSData*>* certificateChain =
        [NSMutableArray arrayWithObject:certificateDER];
    // Apple chain (WWDR G3, Root), matching current `codesign` output.
    static const char* const kWWDRG3PEM =
        "-----BEGIN CERTIFICATE-----\n"
        "MIIEUTCCAzmgAwIBAgIQfK9pCiW3Of57m0R6wXjF7jANBgkqhkiG9w0BAQsFADBi\n"
        "MQswCQYDVQQGEwJVUzETMBEGA1UEChMKQXBwbGUgSW5jLjEmMCQGA1UECxMdQXBw\n"
        "bGUgQ2VydGlmaWNhdGlvbiBBdXRob3JpdHkxFjAUBgNVBAMTDUFwcGxlIFJvb3Qg\n"
        "Q0EwHhcNMjAwMjE5MTgxMzQ3WhcNMzAwMjIwMDAwMDAwWjB1MUQwQgYDVQQDDDtB\n"
        "cHBsZSBXb3JsZHdpZGUgRGV2ZWxvcGVyIFJlbGF0aW9ucyBDZXJ0aWZpY2F0aW9u\n"
        "IEF1dGhvcml0eTELMAkGA1UECwwCRzMxEzARBgNVBAoMCkFwcGxlIEluYy4xCzAJ\n"
        "BgNVBAYTAlVTMIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEA2PWJ/KhZ\n"
        "C4fHTJEuLVaQ03gdpDDppUjvC0O/LYT7JF1FG+XrWTYSXFRknmxiLbTGl8rMPPbW\n"
        "BpH85QKmHGq0edVny6zpPwcR4YS8Rx1mjjmi6LRJ7TrS4RBgeo6TjMrA2gzAg9Dj\n"
        "+ZHWp4zIwXPirkbRYp2SqJBgN31ols2N4Pyb+ni743uvLRfdW/6AWSN1F7gSwe0b\n"
        "5TTO/iK1nkmw5VW/j4SiPKi6xYaVFuQAyZ8D0MyzOhZ71gVcnetHrg21LYwOaU1A\n"
        "0EtMOwSejSGxrC5DVDDOwYqGlJhL32oNP/77HK6XF8J4CjDgXx9UO0m3JQAaN4LS\n"
        "VpelUkl8YDib7wIDAQABo4HvMIHsMBIGA1UdEwEB/wQIMAYBAf8CAQAwHwYDVR0j\n"
        "BBgwFoAUK9BpR5R2Cf70a40uQKb3R01/CF4wRAYIKwYBBQUHAQEEODA2MDQGCCsG\n"
        "AQUFBzABhihodHRwOi8vb2NzcC5hcHBsZS5jb20vb2NzcDAzLWFwcGxlcm9vdGNh\n"
        "MC4GA1UdHwQnMCUwI6AhoB+GHWh0dHA6Ly9jcmwuYXBwbGUuY29tL3Jvb3QuY3Js\n"
        "MB0GA1UdDgQWBBQJ/sAVkPmvZAqSErkmKGMMl+ynsjAOBgNVHQ8BAf8EBAMCAQYw\n"
        "EAYKKoZIhvdjZAYCAQQCBQAwDQYJKoZIhvcNAQELBQADggEBAK1lE+j24IF3RAJH\n"
        "Qr5fpTkg6mKp/cWQyXMT1Z6b0KoPjY3L7QHPbChAW8dVJEH4/M/BtSPp3Ozxb8qA\n"
        "HXfCxGFJJWevD8o5Ja3T43rMMygNDi6hV0Bz+uZcrgZRKe3jhQxPYdwyFot30ETK\n"
        "XXIDMUacrptAGvr04NM++i+MZp+XxFRZ79JI9AeZSWBZGcfdlNHAwWx/eCHvDOs7\n"
        "bJmCS1JgOLU5gm3sUjFTvg+RTElJdI+mUcuER04ddSduvfnSXPN/wmwLCTbiZOTC\n"
        "NwMUGdXqapSqqdv+9poIZ4vvK7iqF0mDr8/LvOnP6pVxsLRFoszlh6oKw0E6eVza\n"
        "UDSdlTs=\n"
        "-----END CERTIFICATE-----\n";
    static const char* const kAppleRootPEM =
        "-----BEGIN CERTIFICATE-----\n"
        "MIIEuzCCA6OgAwIBAgIBAjANBgkqhkiG9w0BAQUFADBiMQswCQYDVQQGEwJVUzET\n"
        "MBEGA1UEChMKQXBwbGUgSW5jLjEmMCQGA1UECxMdQXBwbGUgQ2VydGlmaWNhdGlv\n"
        "biBBdXRob3JpdHkxFjAUBgNVBAMTDUFwcGxlIFJvb3QgQ0EwHhcNMDYwNDI1MjE0\n"
        "MDM2WhcNMzUwMjA5MjE0MDM2WjBiMQswCQYDVQQGEwJVUzETMBEGA1UEChMKQXBw\n"
        "bGUgSW5jLjEmMCQGA1UECxMdQXBwbGUgQ2VydGlmaWNhdGlvbiBBdXRob3JpdHkx\n"
        "FjAUBgNVBAMTDUFwcGxlIFJvb3QgQ0EwggEiMA0GCSqGSIb3DQEBAQUAA4IBDwAw\n"
        "ggEKAoIBAQDkkakJH5HbHkdQ6wXtXnmELes2oldMVeyLGYne+Uts9QerIjAC6Bg+\n"
        "+FAJ039BqJj50cpmnCRrEdCju+QbKsMflZ56DKRHi1vUFjczy8QPTc4UadHJGXL1\n"
        "XQ7Vf1+b8iUDulWPTV0N8WQ1IxVLFVkds5T39pyez1C6wVhQZ48ItCD3y6wsIG9w\n"
        "tj8BMIy3Q88PnT3zK0koGsj+zrW5DtleHNbLPbU6rfQPDgCSC7EhFi501TwN22IW\n"
        "q6NxkkdTVcGvL0Gz+PvjcM3mo0xFfh9Ma1CWQYnEdGILEINBhzOKgbEwWOxaBDKM\n"
        "aLOPHd5lc/9nXmW8Sdh2nzMUZaF3lMktAgMBAAGjggF6MIIBdjAOBgNVHQ8BAf8E\n"
        "BAMCAQYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4EFgQUK9BpR5R2Cf70a40uQKb3\n"
        "R01/CF4wHwYDVR0jBBgwFoAUK9BpR5R2Cf70a40uQKb3R01/CF4wggERBgNVHSAE\n"
        "ggEIMIIBBDCCAQAGCSqGSIb3Y2QFATCB8jAqBggrBgEFBQcCARYeaHR0cHM6Ly93\n"
        "d3cuYXBwbGUuY29tL2FwcGxlY2EvMIHDBggrBgEFBQcCAjCBthqBs1JlbGlhbmNl\n"
        "IG9uIHRoaXMgY2VydGlmaWNhdGUgYnkgYW55IHBhcnR5IGFzc3VtZXMgYWNjZXB0\n"
        "YW5jZSBvZiB0aGUgdGhlbiBhcHBsaWNhYmxlIHN0YW5kYXJkIHRlcm1zIGFuZCBj\n"
        "b25kaXRpb25zIG9mIHVzZSwgY2VydGlmaWNhdGUgcG9saWN5IGFuZCBjZXJ0aWZp\n"
        "Y2F0aW9uIHByYWN0aWNlIHN0YXRlbWVudHMuMA0GCSqGSIb3DQEBBQUAA4IBAQBc\n"
        "NplMLXi37Yyb3PN3m/J20ncwT8EfhYOFG5k9RzfyqZtAjizUsZAS2L70c5vu0mQP\n"
        "y3lPNNiiPvl4/2vIB+x9OYOLUyDTOMSxv5pPCmv/K/xZpwUJfBdAVhEedNO3iyM7\n"
        "R6PVbyTi69G3cN8PReEnyvFteO3ntRcXqNx+IjXKJdXZD9Zr1KIkIxH3oayPc4Fg\n"
        "xhtbCS+SsvhESPBgOJ4V9T0mZyCKM2r3DYLP3uujL/lTaltkwGMzd/c6ByxW69oP\n"
        "IQ7aunMZT7XZNn/Bh1XZp5m5MkL72NVxnn6hUrcbvZNCJBIqxw8dtk2cXmPIS4AX\n"
        "UKqK1drk/NAJBzewdXUh\n"
        "-----END CERTIFICATE-----\n";
    NSArray<NSString*>* chainPEMs = @[ @(kWWDRG3PEM), @(kAppleRootPEM) ];
    for (NSString* pem in chainPEMs) {
        NSString* base64 = [[pem componentsSeparatedByCharactersInSet:
            [NSCharacterSet newlineCharacterSet]] componentsJoinedByString:@""];
        base64 = [base64 stringByReplacingOccurrencesOfString:@"-----BEGIN CERTIFICATE-----"
                                                   withString:@""];
        base64 = [base64 stringByReplacingOccurrencesOfString:@"-----END CERTIFICATE-----"
                                                   withString:@""];
        NSData* der = [[NSData alloc] initWithBase64EncodedString:base64 options:0];
        if (der != nil) {
            [certificateChain addObject:der];
        }
    }
    [certificateChain sortUsingComparator:^NSComparisonResult(NSData* a, NSData* b) {
        NSUInteger common = MIN(a.length, b.length);
        int result = memcmp(a.bytes, b.bytes, common);
        if (result != 0) {
            return result < 0 ? NSOrderedAscending : NSOrderedDescending;
        }
        return a.length < b.length ? NSOrderedAscending
                                   : (a.length > b.length ? NSOrderedDescending
                                                          : NSOrderedSame);
    }];
    NSMutableData* certificates = [NSMutableData data];
    for (NSData* der in certificateChain) {
        [certificates appendData:der];
    }

    NSData* signedData = DERSequence(@[
        DERInteger(1),                          // version
        DERSet(@[ digestAlgorithm ]),           // digestAlgorithms
        DERSequence(@[ OIDData() ]),            // encapContentInfo (detached)
        DERBytes(0xa0, certificates),           // certificates [0] IMPLICIT
        DERSet(@[ signerInfo ])
    ]);
    NSData* contentInfo = DERSequence(@[ OIDSignedData(), DERBytes(0xa0, signedData) ]);

    CFRelease(certificate);
    CFRelease(privateKey);
    return contentInfo;
}

// ---------------------------------------------------------------------------
// Superblob
// ---------------------------------------------------------------------------

static NSData* BuildSuperBlob(NSData* codeDirectory1, NSData* codeDirectory256,
                              NSData* requirements, NSData* xmlEntitlements,
                              NSData* derEntitlements, NSData* cms) {
    NSMutableArray* entries = [NSMutableArray array];
    if (codeDirectory1.length > 0) {
        [entries addObject:@{ @"type" : @0x00000000, @"blob" : codeDirectory1 }];
    }
    if (requirements.length > 0) {
        [entries addObject:@{ @"type" : @0x00000002, @"blob" : requirements }];
    }
    if (xmlEntitlements.length > 0) {
        [entries addObject:@{ @"type" : @0x00000005, @"blob" : xmlEntitlements }];
    }
    if (derEntitlements.length > 0) {
        [entries addObject:@{ @"type" : @0x00000007, @"blob" : derEntitlements }];
    }
    if (codeDirectory256.length > 0) {
        [entries addObject:@{ @"type" : @0x00001000, @"blob" : codeDirectory256 }];
    }
    if (cms.length > 0) {
        [entries addObject:@{ @"type" : @0x00010000, @"blob" : cms }];
    }

    NSMutableData* superblob = [NSMutableData data];
    uint32_t magic = CFSwapInt32HostToBig(0xfade0cc0);
    [superblob appendBytes:&magic length:4];
    uint32_t length = 0;
    [superblob appendBytes:&length length:4];  // patched later
    uint32_t count = CFSwapInt32HostToBig((uint32_t)entries.count);
    [superblob appendBytes:&count length:4];

    uint32_t offset = (uint32_t)(12 + entries.count * 8);
    NSMutableArray* blobs = [NSMutableArray array];
    for (NSDictionary* entry in entries) {
        uint32_t type = CFSwapInt32HostToBig([entry[@"type"] unsignedIntValue]);
        [superblob appendBytes:&type length:4];
        uint32_t blobOffset = CFSwapInt32HostToBig(offset);
        [superblob appendBytes:&blobOffset length:4];
        NSData* blob = entry[@"blob"];
        [blobs addObject:blob];
        offset += (uint32_t)blob.length;
    }
    for (NSData* blob in blobs) {
        [superblob appendData:blob];
    }
    uint32_t totalLength = CFSwapInt32HostToBig((uint32_t)superblob.length);
    memcpy((uint8_t*)superblob.mutableBytes + 4, &totalLength, 4);
    return superblob;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

@implementation MOSAICSigningIdentity

- (instancetype)initWithIdentity:(SecIdentityRef)identity
                     commonName:(NSString*)commonName
                          teamID:(NSString*)teamID {
    self = [super init];
    if (self) {
        CFRetain(identity);
        _identity = identity;
        _commonName = [commonName copy];
        _teamID = [teamID copy];
    }
    return self;
}

- (void)setTeamID:(NSString*)teamID {
    _teamID = [teamID copy];
}

- (void)dealloc {
    if (_identity != NULL) {
        CFRelease(_identity);
    }
}

@end

MOSAICSigningIdentity* MOSAICLoadSigningIdentity(NSData* p12Data, NSString* password,
                                                 NSError** error) {
    NSDictionary* options = @{
        (__bridge NSString*)kSecImportExportPassphrase :
            password != nil ? password : @""
    };
    CFArrayRef items = NULL;
    OSStatus status = SecPKCS12Import((__bridge CFDataRef)p12Data,
                                      (__bridge CFDictionaryRef)options, &items);
    if (status != errSecSuccess) {
        if (error != nullptr) {
            *error = SignerError([NSString stringWithFormat:
                @"Certificato non valido: %@ (OSStatus %d)",
                PKCS12FailureReason(status), (int)status]);
        }
        return nil;
    }
    NSArray* importItems = CFBridgingRelease(items);
    if (importItems.count == 0) {
        if (error != nullptr) {
            *error = SignerError(@"Il file .p12 non contiene identità.");
        }
        return nil;
    }
    NSDictionary* firstItem = importItems.firstObject;
    SecIdentityRef identity =
        (__bridge SecIdentityRef)firstItem[(__bridge NSString*)kSecImportItemIdentity];
    if (identity == NULL) {
        if (error != nullptr) {
            *error = SignerError(@"Il file .p12 non contiene una coppia "
                                 @"certificato/chiave.");
        }
        return nil;
    }

    SecCertificateRef certificate = NULL;
    SecIdentityCopyCertificate(identity, &certificate);
    if (certificate == NULL) {
        if (error != nullptr) {
            *error = SignerError(@"Impossibile leggere il certificato.");
        }
        return nil;
    }

    NSString* commonName = nil;
    CFStringRef cnValue = NULL;
    SecCertificateCopyCommonName(certificate, &cnValue);
    if (cnValue != NULL) {
        commonName = (__bridge_transfer NSString*)cnValue;
    }

    // The Team ID is the organizationalUnitName (2.5.4.11) of the certificate
    // subject. SecCertificateCopyValues is __IPHONE_NA, so walk the DER subject
    // directly — works identically on iOS and macOS.
    NSString* teamID = CertificateSubjectValueForOID(certificate, @"2.5.4.11");
    CFRelease(certificate);

    if (teamID.length == 0) {
        teamID = @"";
    }
    return [[MOSAICSigningIdentity alloc] initWithIdentity:identity
                                                commonName:commonName != nil ? commonName : @""
                                                   teamID:teamID];
}

static NSData* BuildSignatureBlob(NSData* machO, MOSAICSigningIdentity* identity,
                                  NSString* bundleId, BOOL includeRunnerEntitlements,
                                  NSError** error) {
    NSError* parseError = nil;
    MOSAICMachOInfo* info = MOSAICParseMachO(machO, &parseError);
    if (info == nil) {
        if (error != nullptr) {
            *error = parseError;
        }
        return nil;
    }

    NSData* requirements = BuildRequirementsBlob(bundleId, identity.commonName);
    NSData* requirementsSHA256 = SHA256Data(requirements);
    NSData* emptySHA256 = EmptyHash(CC_SHA256_DIGEST_LENGTH);

    NSData* xmlEntitlements = nil;
    NSData* derEntitlements = nil;
    if (includeRunnerEntitlements &&
        !LoadRunnerEntitlements(bundleId, &xmlEntitlements, &derEntitlements, error)) {
        return nil;
    }

    NSArray* specialHashes256;
    if (xmlEntitlements.length > 0 && derEntitlements.length > 0) {
        // Stored in ascending memory order: -7 DER, -6 launch constraints,
        // -5 XML, -4 application, -3 resources, -2 requirements, -1 Info.
        specialHashes256 = @[
            SHA256Data(derEntitlements), emptySHA256,
            SHA256Data(xmlEntitlements), emptySHA256, emptySHA256,
            requirementsSHA256, emptySHA256
        ];
    } else {
        // macOS command-line fallback without an embedded runner.
        specialHashes256 = @[ requirementsSHA256, emptySHA256 ];
    }

    // get-task-allow entitlements require CS_EXECSEG_ALLOW_UNSIGNED. Apple's
    // codesign emits 0x10 for a dylib (0x11 for a main executable); omitting it
    // makes AMFI reject the image even though codesign --strict accepts it.
    const uint64_t execSegFlags = xmlEntitlements.length > 0 ? 0x10 : 0;
    NSData* codeDirectory256 = BuildCodeDirectory(
        machO, info.codeLimit, 32, 2, specialHashes256, bundleId,
        identity.teamID, info.textVMSize, execSegFlags);

    // Current iOS uses one SHA-256 CodeDirectory as the primary slot. Keeping
    // SHA-1 as primary is accepted by macOS tooling but rejected by AMFI on
    // modern devices, even when an alternate SHA-256 directory is present.
    NSData* cms = BuildCMS(codeDirectory256, nil, identity, error);
    if (cms == nil) {
        return nil;
    }
    NSMutableData* cmsSlot = [NSMutableData data];
    uint32_t magic = CFSwapInt32HostToBig(0xfade0b01);
    [cmsSlot appendBytes:&magic length:4];
    uint32_t cmsLength = CFSwapInt32HostToBig((uint32_t)cms.length + 8);
    [cmsSlot appendBytes:&cmsLength length:4];
    [cmsSlot appendData:cms];

    return BuildSuperBlob(codeDirectory256, nil, requirements, xmlEntitlements,
                          derEntitlements, cmsSlot);
}

static NSData* SignMachO(NSData* patchedMachO, MOSAICSigningIdentity* identity,
                         NSString* bundleId, BOOL includeRunnerEntitlements,
                         NSError** error) {
    // Pass 1: build a provisional blob to size the reserved signature space.
    // The blob size only depends on codeLimit, bundleId and the identity, so the
    // final blob (built over the prepared header) has the same size up to a few
    // bytes of CMS variance; reserve some slack.
    NSError* innerError = nil;
    NSData* provisional = BuildSignatureBlob(patchedMachO, identity, bundleId,
                                             includeRunnerEntitlements, &innerError);
    if (provisional == nil) {
        if (error != nullptr) {
            *error = innerError;
        }
        return nil;
    }
    const uint32_t signatureSpace = (uint32_t)provisional.length + 0x40;

    // Prepare: add LC_CODE_SIGNATURE with the reserved size and grow __LINKEDIT.
    // After this point the header is final and covered by the code hashes.
    NSData* prepared = MOSAICPrepareCodeSignature(patchedMachO, signatureSpace,
                                                  &innerError);
    if (prepared == nil) {
        if (error != nullptr) {
            *error = innerError;
        }
        return nil;
    }

    // Pass 2: rebuild the blob over the final header (hashes now include the
    // LC_CODE_SIGNATURE command).
    NSData* blob = BuildSignatureBlob(prepared, identity, bundleId,
                                      includeRunnerEntitlements, &innerError);
    if (blob == nil) {
        if (error != nullptr) {
            *error = innerError;
        }
        return nil;
    }

    // Write the final blob into the reserved area.
    NSData* signedImage = MOSAICWriteCodeSignature(prepared, blob, &innerError);
    if (signedImage == nil) {
        if (error != nullptr) {
            *error = innerError;
        }
        return nil;
    }
    return signedImage;
}

NSData* MOSAICBuildSignatureBlob(NSData* machO, MOSAICSigningIdentity* identity,
                                 NSString* bundleId, NSError** error) {
    return BuildSignatureBlob(machO, identity, bundleId, YES, error);
}

NSData* MOSAICSignGuestMachO(NSData* patchedMachO, MOSAICSigningIdentity* identity,
                             NSString* bundleId, NSError** error) {
    return SignMachO(patchedMachO, identity, bundleId, YES, error);
}

NSData* MOSAICSignNativeMachO(NSData* machO, MOSAICSigningIdentity* identity,
                              NSString* bundleId, NSError** error) {
    // Native provider dylibs are loaded directly by the signed Mosaic host.
    // They must carry a normal dylib code signature, without the AOT runner's
    // application entitlements (those entitlements make AMFI reject dlopen).
    return SignMachO(machO, identity, bundleId, NO, error);
}
