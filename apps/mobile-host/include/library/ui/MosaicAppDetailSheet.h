#import <UIKit/UIKit.h>

#import "MosaicLibrary.h"

NS_ASSUME_NONNULL_BEGIN

@class MosaicAppDetailSheet;

@protocol MosaicAppDetailSheetDelegate <NSObject>
- (void)detailSheet:(MosaicAppDetailSheet*)sheet
       didRequestRun:(MOSAICLibraryEntry*)entry;
- (void)detailSheet:(MosaicAppDetailSheet*)sheet
    didRequestDelete:(MOSAICLibraryEntry*)entry;
- (void)detailSheet:(MosaicAppDetailSheet*)sheet
  didFinishAOTBuild:(MOSAICLibraryEntry*)entry;
@end

/// Modal sheet showing an app's details: metadata, actions and an expandable
/// technical section (hidden by default).
@interface MosaicAppDetailSheet : UIViewController

@property(nonatomic, weak, nullable) id<MosaicAppDetailSheetDelegate> delegate;

- (instancetype)initWithEntry:(MOSAICLibraryEntry*)entry;

@end

NS_ASSUME_NONNULL_END
