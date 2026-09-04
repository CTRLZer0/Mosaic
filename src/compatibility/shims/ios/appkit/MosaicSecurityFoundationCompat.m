/*
 * Mosaic — SecurityFoundation certificate-data compatibility.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * SecurityFoundation's SFCertificateData is fundamentally an Objective-C
 * wrapper around SecCertificateRef. Keep that contract and delegate actual
 * certificate storage/DER handling to the native iOS Security.framework.
 */
#import <Foundation/Foundation.h>
#import <Security/Security.h>

@interface SFCertificateData : NSObject {
@private
    SecCertificateRef _certificate;
}
- (instancetype)initWithCertificate:(SecCertificateRef)certificate;
- (SecCertificateRef)certificate;
- (void)setCertificate:(SecCertificateRef)certificate;
- (BOOL)isEqualToSFCertificateData:(SFCertificateData *)other;
- (NSString *)certTitle;
- (NSData *)pemEncodedTextData;
@end
@implementation SFCertificateData
- (instancetype)initWithCertificate:(SecCertificateRef)certificate {
    self = [super init];
    if (self != nil && certificate != NULL) {
        _certificate = (SecCertificateRef)CFRetain(certificate);
    }
    return self;
}

- (void)dealloc {
    if (_certificate != NULL) CFRelease(_certificate);
}

- (SecCertificateRef)certificate {
    return _certificate;
}

- (void)setCertificate:(SecCertificateRef)certificate {
    if (_certificate == certificate) return;
    if (certificate != NULL) CFRetain(certificate);
    if (_certificate != NULL) CFRelease(_certificate);
    _certificate = certificate;
}
- (NSUInteger)hash {
    if (_certificate == NULL) return 0;
    CFDataRef data = SecCertificateCopyData(_certificate);
    if (data == NULL) return 0;
    NSUInteger value = [(__bridge NSData *)data hash];
    CFRelease(data);
    return value;
}

- (BOOL)isEqual:(id)object {
    if (object == self) return YES;
    if (![object isKindOfClass:[SFCertificateData class]]) return NO;
    return [self isEqualToSFCertificateData:object];
}

- (BOOL)isEqualToSFCertificateData:(SFCertificateData *)other {
    if (other == nil) return NO;
    SecCertificateRef rhs = [other certificate];
    if (_certificate == rhs) return YES;
    if (_certificate == NULL || rhs == NULL) return NO;
    return CFEqual(_certificate, rhs);
}

- (NSString *)certTitle {
    if (_certificate == NULL) return nil;
    return CFBridgingRelease(SecCertificateCopySubjectSummary(_certificate));
}
- (NSData *)pemEncodedTextData {
    if (_certificate == NULL) return nil;
    CFDataRef der = SecCertificateCopyData(_certificate);
    if (der == NULL) return nil;
    NSString *body = [(__bridge NSData *)der base64EncodedStringWithOptions:
        NSDataBase64Encoding64CharacterLineLength | NSDataBase64EncodingEndLineWithLineFeed];
    CFRelease(der);
    NSString *pem = [NSString stringWithFormat:
        @"-----BEGIN CERTIFICATE-----\n%@\n-----END CERTIFICATE-----\n", body];
    return [pem dataUsingEncoding:NSUTF8StringEncoding];
}
@end
