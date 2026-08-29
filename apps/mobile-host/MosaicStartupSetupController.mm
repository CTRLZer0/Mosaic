/*
 * Mosaic — first-run bootstrap controller implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Installs the mandatory curl package before normal first-run use.
 * Changelog: 2026-08-29 — initial controller.
 */
#import "MosaicStartupSetupController.h"
#import "MosaicToolchainManager.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicStartupSetupController ()
@property(nonatomic, strong) UIActivityIndicatorView* spinner;
@property(nonatomic, strong) UILabel* statusLabel;
@property(nonatomic, strong) UIButton* retryButton;
@property(nonatomic, assign) BOOL started;
@end

@implementation MosaicStartupSetupController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;

    UIImageView* icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"shippingbox.and.arrow.backward"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.labelColor;
    icon.contentMode = UIViewContentModeScaleAspectFit;

    UILabel* title = [[UILabel alloc] init];
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle1];
    title.adjustsFontForContentSizeCategory = YES;
    title.textAlignment = NSTextAlignmentCenter;
    title.text = @"Configurazione Mosaic";

    UILabel* detail = [[UILabel alloc] init];
    detail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    detail.adjustsFontForContentSizeCategory = YES;
    detail.textColor = UIColor.secondaryLabelColor;
    detail.textAlignment = NSTextAlignmentCenter;
    detail.numberOfLines = 0;
    detail.text = @"Mosaic installa il set minimo di strumenti aggiornabili. curl è richiesto per il bootstrap e verrà mantenuto aggiornato automaticamente.";

    self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleLarge];
    [self.spinner startAnimating];

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.textAlignment = NSTextAlignmentCenter;
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.text = @"Preparazione catalogo e download di curl…";

    self.retryButton = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.retryButton setTitle:@"Riprova" forState:UIControlStateNormal];
    self.retryButton.hidden = YES;
    [self.retryButton addTarget:self action:@selector(retry) forControlEvents:UIControlEventTouchUpInside];

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[
        icon, title, detail, self.spinner, self.statusLabel, self.retryButton
    ]];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.alignment = UIStackViewAlignmentCenter;
    stack.spacing = 18.0;
    [self.view addSubview:stack];

    UILayoutGuide* safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [stack.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
        [stack.centerYAnchor constraintEqualToAnchor:safe.centerYAnchor],
        [stack.leadingAnchor constraintGreaterThanOrEqualToAnchor:safe.leadingAnchor constant:28.0],
        [stack.trailingAnchor constraintLessThanOrEqualToAnchor:safe.trailingAnchor constant:-28.0],
        [stack.widthAnchor constraintLessThanOrEqualToConstant:560.0],
        [icon.widthAnchor constraintEqualToConstant:72.0],
        [icon.heightAnchor constraintEqualToConstant:72.0],
    ]];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    if (!self.started) [self beginBootstrap];
}

- (void)beginBootstrap {
    self.started = YES;
    self.retryButton.hidden = YES;
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = @"Preparazione catalogo e download di curl…";
    [self.spinner startAnimating];
    __weak typeof(self) weakSelf = self;
    [MosaicToolchainManager.sharedManager ensureBootstrapWithCompletion:^(NSError* error) {
        typeof(self) self = weakSelf;
        if (self == nil) return;
        if (error != nil) {
            [self.spinner stopAnimating];
            self.statusLabel.textColor = UIColor.systemRedColor;
            self.statusLabel.text = error.localizedDescription;
            self.retryButton.hidden = NO;
            return;
        }
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.statusLabel.text = @"curl installato. Mosaic è pronto.";
        [self.spinner stopAnimating];
        if (self.completionHandler != nil) self.completionHandler();
    }];
}

- (void)retry {
    self.started = NO;
    [self beginBootstrap];
}

@end

NS_ASSUME_NONNULL_END
