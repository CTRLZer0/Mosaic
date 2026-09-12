// Mosaic ? backend-neutral NSOpenGL semantic state.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/appkit/SemanticOpenGL.h>
#include <string.h>

static int32_t defaultPixel(uint32_t a) {
    switch (a) {
        case MosaicAppKitOpenGLPFADoubleBuffer: return 1;
        case MosaicAppKitOpenGLPFAColorSize: return 32;
        case MosaicAppKitOpenGLPFAAlphaSize: return 8;
        case MosaicAppKitOpenGLPFADepthSize: return 24;
        case MosaicAppKitOpenGLPFAStencilSize: return 8;
        case MosaicAppKitOpenGLPFAAccelerated: return 1;
        case MosaicAppKitOpenGLPFACompliant: return 1;
        case MosaicAppKitOpenGLPFAWindow: return 1;
        case MosaicAppKitOpenGLPFAScreenMask: return -1;
        case MosaicAppKitOpenGLPFAOpenGLProfile: return MosaicAppKitOpenGLProfileVersion3_2Core;
        case MosaicAppKitOpenGLPFAVirtualScreenCount: return 1;
        default: return 0;
    }
}
void MosaicAppKitOpenGLPixelFormatInit(MosaicAppKitOpenGLPixelFormatSemanticState* state) {
    if (state) memset(state,0,sizeof(*state));
}
int MosaicAppKitOpenGLPixelAttributeConsumesValue(uint32_t a) {
    switch(a) {
        case 7: case 8: case 11: case 12: case 13: case 14:
        case 55: case 56: case 70: case 84: case 99: return 1;
        default: return 0;
    }
}
void MosaicAppKitOpenGLPixelFormatSet(MosaicAppKitOpenGLPixelFormatSemanticState* state,
                                      uint32_t a, int32_t v) {
    if (!state || a>128) return; state->values[a]=v; state->explicitValues[a]=1;
}
int32_t MosaicAppKitOpenGLPixelFormatGet(const MosaicAppKitOpenGLPixelFormatSemanticState* state,
                                         uint32_t a, int32_t screen) {
    if (screen != 0) return 0;
    int32_t v=(state && a<=128 && state->explicitValues[a]) ? state->values[a] : defaultPixel(a);
    if (a==MosaicAppKitOpenGLPFAColorSize && v<32) v=32;
    if (a==MosaicAppKitOpenGLPFAScreenMask) v=-1;
    return v;
}
void MosaicAppKitOpenGLContextInit(MosaicAppKitOpenGLContextSemanticState* state,
                                   uintptr_t pf, uintptr_t share) {
    if (!state) return; memset(state,0,sizeof(*state));
    state->pixelFormat=pf; state->shareContext=share;
    state->rasterizationEnable=1; state->swapInterval=1; state->surfaceOrder=1;
    state->surfaceOpacity=1; state->gpuVertexProcessing=1;
    state->gpuFragmentProcessing=1; state->swapsInFlight=1;
}
void MosaicAppKitOpenGLContextSetView(MosaicAppKitOpenGLContextSemanticState* state, uintptr_t view) {
    if (!state) return; state->view=view; state->hasDrawable=view!=0;
}
int MosaicAppKitOpenGLContextSetParameter(MosaicAppKitOpenGLContextSemanticState* s,
                                          int64_t p, int32_t v) {
    if (!s) return 0; int32_t* slot=0;
    switch(p){case 221:slot=&s->rasterizationEnable;break;case 222:slot=&s->swapInterval;break;
    case 235:slot=&s->surfaceOrder;break;case 236:slot=&s->surfaceOpacity;break;
    case 309:slot=&s->currentRendererID;break;case 310:slot=&s->gpuVertexProcessing;break;
    case 311:slot=&s->gpuFragmentProcessing;break;case 314:slot=&s->hasDrawable;break;
    case 315:slot=&s->swapsInFlight;break;default:return 0;} *slot=v; return 1;
}
int MosaicAppKitOpenGLContextGetParameter(const MosaicAppKitOpenGLContextSemanticState* s,
                                          int64_t p, int32_t* v) {
    if (!s||!v) return 0;
    switch(p){case 221:*v=s->rasterizationEnable;break;case 222:*v=s->swapInterval;break;
    case 235:*v=s->surfaceOrder;break;case 236:*v=s->surfaceOpacity;break;
    case 309:*v=s->currentRendererID;break;case 310:*v=s->gpuVertexProcessing;break;
    case 311:*v=s->gpuFragmentProcessing;break;case 314:*v=s->hasDrawable;break;
    case 315:*v=s->swapsInFlight;break;default:return 0;} return 1;
}
int MosaicAppKitOpenGLContextSetVirtualScreen(MosaicAppKitOpenGLContextSemanticState* s,
                                              int32_t screen) {
    if (!s || screen != 0) return 0; s->virtualScreen=0; return 1;
}
