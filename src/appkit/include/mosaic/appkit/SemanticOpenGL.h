// Mosaic ? backend-neutral NSOpenGL semantic state.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum {
    MosaicAppKitOpenGLPFATripleBuffer=3, MosaicAppKitOpenGLPFADoubleBuffer=5,
    MosaicAppKitOpenGLPFAStereo=6, MosaicAppKitOpenGLPFAAuxBuffers=7,
    MosaicAppKitOpenGLPFAColorSize=8, MosaicAppKitOpenGLPFAAlphaSize=11,
    MosaicAppKitOpenGLPFADepthSize=12, MosaicAppKitOpenGLPFAStencilSize=13,
    MosaicAppKitOpenGLPFAAccumSize=14, MosaicAppKitOpenGLPFASampleBuffers=55,
    MosaicAppKitOpenGLPFASamples=56, MosaicAppKitOpenGLPFAAccelerated=73,
    MosaicAppKitOpenGLPFAWindow=80, MosaicAppKitOpenGLPFACompliant=83,
    MosaicAppKitOpenGLPFAScreenMask=84, MosaicAppKitOpenGLPFAOpenGLProfile=99,
    MosaicAppKitOpenGLPFAVirtualScreenCount=128
};
enum {
    MosaicAppKitOpenGLCPRasterizationEnable=221, MosaicAppKitOpenGLCPSwapInterval=222,
    MosaicAppKitOpenGLCPSurfaceOrder=235, MosaicAppKitOpenGLCPSurfaceOpacity=236,
    MosaicAppKitOpenGLCPCurrentRendererID=309, MosaicAppKitOpenGLCPGPUVertexProcessing=310,
    MosaicAppKitOpenGLCPGPUFragmentProcessing=311, MosaicAppKitOpenGLCPHasDrawable=314,
    MosaicAppKitOpenGLCPMPSwapsInFlight=315
};
enum { MosaicAppKitOpenGLProfileVersion3_2Core=0x3200 };

typedef struct MosaicAppKitOpenGLPixelFormatSemanticState {
    int32_t values[129];
    uint8_t explicitValues[129];
} MosaicAppKitOpenGLPixelFormatSemanticState;

typedef struct MosaicAppKitOpenGLContextSemanticState {
    uintptr_t pixelFormat;
    uintptr_t shareContext;
    uintptr_t view;
    int32_t rasterizationEnable;
    int32_t swapInterval;
    int32_t surfaceOrder;
    int32_t surfaceOpacity;
    int32_t currentRendererID;
    int32_t gpuVertexProcessing;
    int32_t gpuFragmentProcessing;
    int32_t hasDrawable;
    int32_t swapsInFlight;
    int32_t virtualScreen;
} MosaicAppKitOpenGLContextSemanticState;

void MosaicAppKitOpenGLPixelFormatInit(MosaicAppKitOpenGLPixelFormatSemanticState* state);
int MosaicAppKitOpenGLPixelAttributeConsumesValue(uint32_t attribute);
void MosaicAppKitOpenGLPixelFormatSet(MosaicAppKitOpenGLPixelFormatSemanticState* state,
                                      uint32_t attribute, int32_t value);
int32_t MosaicAppKitOpenGLPixelFormatGet(const MosaicAppKitOpenGLPixelFormatSemanticState* state,
                                         uint32_t attribute, int32_t virtualScreen);
void MosaicAppKitOpenGLContextInit(MosaicAppKitOpenGLContextSemanticState* state,
                                   uintptr_t pixelFormat, uintptr_t shareContext);
void MosaicAppKitOpenGLContextSetView(MosaicAppKitOpenGLContextSemanticState* state, uintptr_t view);
int MosaicAppKitOpenGLContextSetParameter(MosaicAppKitOpenGLContextSemanticState* state,
                                          int64_t parameter, int32_t value);
int MosaicAppKitOpenGLContextGetParameter(const MosaicAppKitOpenGLContextSemanticState* state,
                                          int64_t parameter, int32_t* value);
int MosaicAppKitOpenGLContextSetVirtualScreen(MosaicAppKitOpenGLContextSemanticState* state,
                                              int32_t screen);
#ifdef __cplusplus
}
#endif
