/*
 * Mosaic — compatibility doctor.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: explainable, app-agnostic compatibility analysis for imported guests.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicCompatibilityDoctor.h"

#import "MosaicLibrary.h"
#import "MosaicMachO.h"

#import <mach/machine.h>
#import <mach-o/loader.h>
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@implementation MosaicCompatibilityFinding
@end
@implementation MosaicCompatibilityReport
@end

static MosaicCompatibilityFinding* MosaicFinding(MosaicCompatibilityFindingSeverity severity,
                                                  NSString* title,
                                                  NSString* detail,
                                                  NSString* symbol) {
    MosaicCompatibilityFinding* finding = [[MosaicCompatibilityFinding alloc] init];
    finding.severity = severity;
    finding.title = title ?: @"";
    finding.detail = detail ?: @"";
    finding.symbolName = symbol ?: @"info.circle";
    return finding;
}

@implementation MosaicCompatibilityDoctor

+ (instancetype)sharedDoctor {
    static MosaicCompatibilityDoctor* doctor;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ doctor = [[self alloc] init]; });
    return doctor;
}

- (NSURL*)executableURLForEntry:(MOSAICLibraryEntry*)entry {
    NSURL* bundle = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry];
    if (entry.executablePath.length == 0) return nil;
    if ([entry.executablePath hasPrefix:@"/"]) return [NSURL fileURLWithPath:entry.executablePath];
    return [bundle URLByAppendingPathComponent:entry.executablePath];
}

- (NSUInteger)countDirectoriesWithExtensions:(NSSet<NSString*>*)extensions root:(NSURL*)root {
    if (root == nil) return 0;
    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:root
 includingPropertiesForKeys:@[ NSURLIsDirectoryKey ]
                    options:NSDirectoryEnumerationSkipsHiddenFiles |
                            NSDirectoryEnumerationSkipsPackageDescendants
               errorHandler:^BOOL(NSURL* url, NSError* error) {
        (void)url; (void)error; return YES;
    }];
    NSUInteger count = 0;
    for (NSURL* url in enumerator) {
        if ([extensions containsObject:url.pathExtension.lowercaseString]) count += 1;
        if (count >= 4096) break;
    }
    return count;
}

- (MosaicCompatibilityReport*)analyzeEntry:(MOSAICLibraryEntry*)entry {
    MosaicCompatibilityReport* report = [[MosaicCompatibilityReport alloc] init];
    NSMutableArray<MosaicCompatibilityFinding*>* findings = [NSMutableArray array];
    NSInteger score = 100;
    MOSAICLibraryManager* library = MOSAICLibraryManager.sharedManager;
    NSURL* bundleURL = [library bundleURLForEntry:entry];
    report.bundleSize = [library bundleSizeForEntry:entry];
    report.frameworkCount = [self countDirectoriesWithExtensions:[NSSet setWithObject:@"framework"]
                                                            root:bundleURL];
    report.pluginCount = [self countDirectoriesWithExtensions:
        [NSSet setWithObjects:@"plugin", @"bundle", @"appex", nil] root:bundleURL];

    NSURL* executableURL = [self executableURLForEntry:entry];
    NSData* executable = executableURL != nil
        ? [NSData dataWithContentsOfURL:executableURL options:NSDataReadingMappedIfSafe error:nil] : nil;
    NSError* parseError = nil;
    MOSAICMachOInfo* info = executable.length > 0 ? MOSAICParseMachO(executable, &parseError) : nil;
    if (info == nil) {
        score -= 70;
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityError,
            @"Eseguibile non analizzabile",
            parseError.localizedDescription ?: @"Mosaic non ha trovato un Mach-O ARM64 thin supportato.",
            @"xmark.octagon.fill")];
    } else {
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeveritySuccess,
            @"Mach-O 64 bit valido",
            [NSString stringWithFormat:@"LC_MAIN offset 0x%llx, __TEXT %.1f MiB.",
                info.entryPointOffset, (double)info.textVMSize / (1024.0 * 1024.0)],
            @"checkmark.seal.fill")];
        if (info.cputype == CPU_TYPE_ARM64) {
            [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeveritySuccess,
                @"Architettura ARM64 nativa",
                @"Non è necessaria traduzione x86-64 per il binario principale.",
                @"cpu.fill")];
        } else {
            score -= 55;
            [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityError,
                @"Architettura non nativa",
                @"Il percorso AOT device di Mosaic richiede attualmente ARM64 per il binario principale.",
                @"cpu")];
        }
        if (info.entryPointOffset == 0) {
            score -= 12;
            [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityWarning,
                @"LC_MAIN assente",
                @"Il launcher potrebbe dover usare un percorso di ingresso alternativo.",
                @"arrow.turn.down.right")];
        }
        if (info.platform == PLATFORM_MACOS) {
            [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityInfo,
                @"Target macOS rilevato",
                @"La preparazione AOT riscriverà il platform metadata sul percorso iOS del runner.",
                @"desktopcomputer")];
        }
        if (info.loadCommandFreeSpace < 128) {
            score -= 5;
            [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityWarning,
                @"Spazio load-command ridotto",
                [NSString stringWithFormat:@"Restano %u byte prima di __text; il patcher potrebbe dover riallocare metadata.",
                 info.loadCommandFreeSpace], @"shippingbox")];
        }
    }

    MOSAICCompatibilityState state = [library compatibilityStateForEntry:entry];
    if ([library isAOTReady:entry]) {
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeveritySuccess,
            @"AOT pronto", @"Il bundle dispone già dell'artefatto AOT richiesto dal device runner.",
            @"bolt.fill")];
    } else if (state == MOSAICCompatibilityStatePreparationRequired) {
        score -= 4;
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityInfo,
            @"Preparazione AOT richiesta",
            @"Mosaic può generare automaticamente l'artefatto al primo avvio.",
            @"hammer.fill")];
    } else if (state == MOSAICCompatibilityStateUnsupported) {
        score -= 40;
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityError,
            @"Stato libreria non supportato",
            @"Il controllo preliminare della libreria ha rilevato una condizione bloccante.",
            @"nosign")];
    } else if (state == MOSAICCompatibilityStateExperimental) {
        score -= 12;
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityWarning,
            @"Percorso sperimentale", @"L'app usa una configurazione che Mosaic considera ancora sperimentale.",
            @"testtube.2")];
    }

    if (report.frameworkCount > 0) {
        NSUInteger penalty = MIN((NSUInteger)12, report.frameworkCount / 12);
        score -= (NSInteger)penalty;
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityInfo,
            @"Framework incorporati",
            [NSString stringWithFormat:@"%lu framework nel bundle; verranno inclusi nell'analisi delle dipendenze.",
             (unsigned long)report.frameworkCount], @"square.stack.3d.up.fill")];
    }
    if (report.pluginCount > 0) {
        score -= MIN((NSInteger)8, (NSInteger)report.pluginCount / 4);
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityWarning,
            @"Plugin o bundle dinamici",
            [NSString stringWithFormat:@"%lu componenti caricabili dinamicamente richiedono verifica del dependency graph e della sandbox.",
             (unsigned long)report.pluginCount], @"puzzlepiece.extension")];
    }

    NSURL* entitlementsCandidate = [bundleURL URLByAppendingPathComponent:@"Contents/embedded.provisionprofile"];
    if ([NSFileManager.defaultManager fileExistsAtPath:entitlementsCandidate.path]) {
        [findings addObject:MosaicFinding(MosaicCompatibilityFindingSeverityInfo,
            @"Profilo incorporato rilevato",
            @"Le identità/entitlement originali non vengono considerate autorizzazioni del guest Mosaic.",
            @"lock.shield.fill")];
    }

    score = MIN(100, MAX(0, score));
    report.score = score;
    if (score >= 90) report.summary = @"Ottima compatibilità preliminare";
    else if (score >= 75) report.summary = @"Buona compatibilità preliminare";
    else if (score >= 50) report.summary = @"Compatibilità sperimentale";
    else report.summary = @"Intervento richiesto";
    report.findings = findings;
    return report;
}

@end

@interface MosaicCompatibilityDoctorController ()
@property(nonatomic, strong) MOSAICLibraryEntry* entry;
@property(nonatomic, strong) MosaicCompatibilityReport* report;
@end

@implementation MosaicCompatibilityDoctorController

- (instancetype)initWithEntry:(MOSAICLibraryEntry*)entry {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) _entry = entry;
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"activity.compatibility_doctor");
    self.report = [MosaicCompatibilityDoctor.sharedDoctor analyzeEntry:self.entry];
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView { (void)tableView; return 2; }
- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? 1 : (NSInteger)self.report.findings.count;
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? self.entry.name : @"Analisi";
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* identifier = @"MosaicCompatibilityDoctorCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.detailTextLabel.numberOfLines = 0;
    if (indexPath.section == 0) {
        cell.textLabel.text = MOSAICLF(@"compatibility.doctor.score_summary_format", (long)self.report.score, self.report.summary);
        cell.detailTextLabel.text = MOSAICLF(@"compatibility.doctor.architecture_counts_format",
            [MOSAICLibraryManager formattedSize:self.report.bundleSize],
            (unsigned long)self.report.frameworkCount, (unsigned long)self.report.pluginCount);
        cell.imageView.image = [UIImage systemImageNamed:@"stethoscope"];
        return cell;
    }
    MosaicCompatibilityFinding* finding = self.report.findings[(NSUInteger)indexPath.row];
    cell.textLabel.text = finding.title;
    cell.detailTextLabel.text = finding.detail;
    cell.imageView.image = [UIImage systemImageNamed:finding.symbolName];
    return cell;
}

@end

NS_ASSUME_NONNULL_END
