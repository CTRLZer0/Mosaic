#include <mosaic/appkit/UIKitPresenter.h>

#include <cassert>

int main() {
    MosaicUIKitPresenterReset();
    assert(MosaicUIKitPresenterObjectCount() == 0);

    const MosaicUIKitRect windowFrame{20.0, 30.0, 640.0, 480.0};
    const MosaicUIKitHandle window = MosaicUIKitPresenterCreateWindow(windowFrame);
    assert(window != 0);
    assert(MosaicUIKitPresenterObjectKind(window) == MOSAIC_UIKIT_OBJECT_WINDOW);
    assert(!MosaicUIKitPresenterIsVisible(window));

    const MosaicUIKitHandle content = MosaicUIKitPresenterWindowContentView(window);
    assert(content != 0);
    assert(MosaicUIKitPresenterObjectKind(content) == MOSAIC_UIKIT_OBJECT_VIEW);
    assert(MosaicUIKitPresenterWindowContentView(window) == content);

    const MosaicUIKitRect labelFrame{12.0, 18.0, 240.0, 36.0};
    const MosaicUIKitHandle label = MosaicUIKitPresenterCreateLabel(labelFrame, "Legacy32 UIKit");
    assert(label != 0);
    assert(MosaicUIKitPresenterObjectKind(label) == MOSAIC_UIKIT_OBJECT_LABEL);
    MosaicUIKitPresenterAddSubview(content, label);
    assert(MosaicUIKitPresenterSuperview(label) == content);
    assert(MosaicUIKitPresenterSubviewCount(content) == 1);
    assert(MosaicUIKitPresenterSubviewAtIndex(content, 0) == label);

    const MosaicUIKitHandle back = MosaicUIKitPresenterCreateView({0.0, 0.0, 20.0, 20.0});
    const MosaicUIKitHandle middle = MosaicUIKitPresenterCreateView({0.0, 0.0, 20.0, 20.0});
    assert(back != 0 && middle != 0);
    MosaicUIKitPresenterPlaceSubview(content, back, 0, 0, MOSAIC_UIKIT_SUBVIEW_BACK);
    MosaicUIKitPresenterPlaceSubview(content, middle, label, 0, MOSAIC_UIKIT_SUBVIEW_BELOW);
    assert(MosaicUIKitPresenterSubviewCount(content) == 3);
    assert(MosaicUIKitPresenterSubviewAtIndex(content, 0) == back);
    assert(MosaicUIKitPresenterSubviewAtIndex(content, 1) == middle);
    assert(MosaicUIKitPresenterSubviewAtIndex(content, 2) == label);

    MosaicUIKitPresenterPlaceSubview(content, back, 0, 0, MOSAIC_UIKIT_SUBVIEW_FRONT);
    assert(MosaicUIKitPresenterSubviewAtIndex(content, 2) == back);
    MosaicUIKitPresenterRemoveFromSuperview(middle);
    assert(MosaicUIKitPresenterSuperview(middle) == 0);
    assert(MosaicUIKitPresenterSubviewCount(content) == 2);

    const MosaicUIKitRect movedFrame{16.0, 24.0, 320.0, 44.0};
    MosaicUIKitPresenterSetFrame(label, movedFrame);
    const MosaicUIKitRect actual = MosaicUIKitPresenterFrame(label);
    assert(actual.x == movedFrame.x && actual.y == movedFrame.y);
    assert(actual.width == movedFrame.width && actual.height == movedFrame.height);

    MosaicUIKitPresenterSetLabelText(label, "One presenter");
    MosaicUIKitPresenterSetTitle(window, "Mosaic UIKit");
    MosaicUIKitPresenterPresent(window);
    assert(MosaicUIKitPresenterIsVisible(window));
    assert(MosaicUIKitPresenterPresentedWindowCount() == 1);

    // Re-presenting the same semantic window must not duplicate presenter state.
    MosaicUIKitPresenterPresent(window);
    assert(MosaicUIKitPresenterPresentedWindowCount() == 1);
    MosaicUIKitPresenterHide(window);
    assert(!MosaicUIKitPresenterIsVisible(window));
    assert(MosaicUIKitPresenterObjectCount() == 5);

    MosaicUIKitPresenterReset();
    assert(MosaicUIKitPresenterObjectCount() == 0);
    return 0;
}
