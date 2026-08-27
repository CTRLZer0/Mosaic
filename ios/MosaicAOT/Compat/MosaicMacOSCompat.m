#import <Foundation/Foundation.h>

#include <stdint.h>

// Compatibility surface for macOS-only SDKs used by Chromium. Features that
// have an iOS equivalent are routed to native frameworks by the Mach-O patcher;
// this file only supplies optional desktop services so dyld can construct the
// image. Each stub is deliberately inert until a feature-specific bridge is
// implemented (printing, disk arbitration, global hotkeys, etc.).

#define MOSAIC_STUB_CLASS(name) \
    @interface name : NSObject @end \
    @implementation name @end

MOSAIC_STUB_CLASS(CWWiFiClient)
MOSAIC_STUB_CLASS(IOBluetoothDevice)
MOSAIC_STUB_CLASS(IOBluetoothDeviceInquiry)
MOSAIC_STUB_CLASS(IOBluetoothHostController)
MOSAIC_STUB_CLASS(IOBluetoothL2CAPChannel)
MOSAIC_STUB_CLASS(IOBluetoothRFCOMMChannel)
MOSAIC_STUB_CLASS(IOBluetoothSDPServiceRecord)
MOSAIC_STUB_CLASS(IOBluetoothSDPUUID)
MOSAIC_STUB_CLASS(ODNode)
MOSAIC_STUB_CLASS(ODQuery)
MOSAIC_STUB_CLASS(ODRecord)
MOSAIC_STUB_CLASS(ODSession)
MOSAIC_STUB_CLASS(SCContentFilter)
MOSAIC_STUB_CLASS(SCContentSharingPicker)
MOSAIC_STUB_CLASS(SCScreenshotManager)
MOSAIC_STUB_CLASS(SCShareableContent)
MOSAIC_STUB_CLASS(SCStream)
MOSAIC_STUB_CLASS(SCStreamConfiguration)
MOSAIC_STUB_CLASS(SFCertificatePanel)

#define MOSAIC_STUB_FUNCTION(name) \
    __attribute__((visibility("default"))) uintptr_t name(void) { return 0; }

MOSAIC_STUB_FUNCTION(AXObserverAddNotification)
MOSAIC_STUB_FUNCTION(AXObserverCreateWithInfoCallback)
MOSAIC_STUB_FUNCTION(AXObserverGetRunLoopSource)
MOSAIC_STUB_FUNCTION(AXTextMarkerCreate)
MOSAIC_STUB_FUNCTION(AXTextMarkerGetBytePtr)
MOSAIC_STUB_FUNCTION(AXTextMarkerGetLength)
MOSAIC_STUB_FUNCTION(AXTextMarkerGetTypeID)
MOSAIC_STUB_FUNCTION(AXTextMarkerRangeCopyEndMarker)
MOSAIC_STUB_FUNCTION(AXTextMarkerRangeCopyStartMarker)
MOSAIC_STUB_FUNCTION(AXTextMarkerRangeCreate)
MOSAIC_STUB_FUNCTION(AXTextMarkerRangeGetTypeID)
MOSAIC_STUB_FUNCTION(AXUIElementCopyActionNames)
MOSAIC_STUB_FUNCTION(AXUIElementCopyAttributeNames)
MOSAIC_STUB_FUNCTION(AXUIElementCopyAttributeValue)
MOSAIC_STUB_FUNCTION(AXUIElementCopyParameterizedAttributeNames)
MOSAIC_STUB_FUNCTION(AXUIElementCopyParameterizedAttributeValue)
MOSAIC_STUB_FUNCTION(AXUIElementCreateApplication)
MOSAIC_STUB_FUNCTION(AXUIElementGetTypeID)
MOSAIC_STUB_FUNCTION(AXUIElementPerformAction)
MOSAIC_STUB_FUNCTION(AXUIElementSetAttributeValue)
MOSAIC_STUB_FUNCTION(AXValueCreate)
MOSAIC_STUB_FUNCTION(AXValueGetType)
MOSAIC_STUB_FUNCTION(AXValueGetTypeID)
MOSAIC_STUB_FUNCTION(AXValueGetValue)
MOSAIC_STUB_FUNCTION(GetProcessInformation)
MOSAIC_STUB_FUNCTION(PMCopyPageFormat)
MOSAIC_STUB_FUNCTION(PMCopyPrintSettings)
MOSAIC_STUB_FUNCTION(PMCreatePageFormatWithPMPaper)
MOSAIC_STUB_FUNCTION(PMGetAdjustedPageRect)
MOSAIC_STUB_FUNCTION(PMGetAdjustedPaperRect)
MOSAIC_STUB_FUNCTION(PMGetOrientation)
MOSAIC_STUB_FUNCTION(PMGetPageFormatPaper)
MOSAIC_STUB_FUNCTION(PMPageFormatCreateDataRepresentation)
MOSAIC_STUB_FUNCTION(PMPageFormatCreateWithDataRepresentation)
MOSAIC_STUB_FUNCTION(PMPaperCreateCustom)
MOSAIC_STUB_FUNCTION(PMPaperGetHeight)
MOSAIC_STUB_FUNCTION(PMPaperGetMargins)
MOSAIC_STUB_FUNCTION(PMPaperGetPPDPaperName)
MOSAIC_STUB_FUNCTION(PMPaperGetWidth)
MOSAIC_STUB_FUNCTION(PMPrintSettingsCreateDataRepresentation)
MOSAIC_STUB_FUNCTION(PMPrintSettingsCreateWithDataRepresentation)
MOSAIC_STUB_FUNCTION(PMPrintSettingsSetJobName)
MOSAIC_STUB_FUNCTION(PMPrintSettingsSetValue)
MOSAIC_STUB_FUNCTION(PMPrinterCreateFromPrinterID)
MOSAIC_STUB_FUNCTION(PMPrinterGetID)
MOSAIC_STUB_FUNCTION(PMPrinterGetIndexedPrinterResolution)
MOSAIC_STUB_FUNCTION(PMPrinterGetPaperList)
MOSAIC_STUB_FUNCTION(PMPrinterGetPrinterResolutionCount)
MOSAIC_STUB_FUNCTION(PMPrinterSetOutputResolution)
MOSAIC_STUB_FUNCTION(PMRelease)
MOSAIC_STUB_FUNCTION(PMSessionBeginCGDocumentNoDialog)
MOSAIC_STUB_FUNCTION(PMSessionBeginPageNoDialog)
MOSAIC_STUB_FUNCTION(PMSessionCopyDestinationFormat)
MOSAIC_STUB_FUNCTION(PMSessionCopyDestinationLocation)
MOSAIC_STUB_FUNCTION(PMSessionEndDocumentNoDialog)
MOSAIC_STUB_FUNCTION(PMSessionEndPageNoDialog)
MOSAIC_STUB_FUNCTION(PMSessionGetCGGraphicsContext)
MOSAIC_STUB_FUNCTION(PMSessionGetCurrentPrinter)
MOSAIC_STUB_FUNCTION(PMSessionGetDestinationType)
MOSAIC_STUB_FUNCTION(PMSessionSetCurrentPMPrinter)
MOSAIC_STUB_FUNCTION(PMSessionSetDestination)
MOSAIC_STUB_FUNCTION(PMSessionValidatePageFormat)
MOSAIC_STUB_FUNCTION(PMSessionValidatePrintSettings)
MOSAIC_STUB_FUNCTION(PMSetCollate)
MOSAIC_STUB_FUNCTION(PMSetCopies)
MOSAIC_STUB_FUNCTION(PMSetDuplex)
MOSAIC_STUB_FUNCTION(PMSetOrientation)
MOSAIC_STUB_FUNCTION(SetApplicationIsDaemon)
MOSAIC_STUB_FUNCTION(TransformProcessType)
MOSAIC_STUB_FUNCTION(UAZoomChangeFocus)
MOSAIC_STUB_FUNCTION(UAZoomEnabled)

MOSAIC_STUB_FUNCTION(AEProcessEvent)
MOSAIC_STUB_FUNCTION(CallNextEventHandler)
MOSAIC_STUB_FUNCTION(DisableSecureEventInput)
MOSAIC_STUB_FUNCTION(EnableSecureEventInput)
MOSAIC_STUB_FUNCTION(GetApplicationEventTarget)
MOSAIC_STUB_FUNCTION(GetCurrentKeyModifiers)
MOSAIC_STUB_FUNCTION(GetEventKind)
MOSAIC_STUB_FUNCTION(GetEventParameter)
MOSAIC_STUB_FUNCTION(InstallEventHandler)
MOSAIC_STUB_FUNCTION(LMGetKbdLast)
MOSAIC_STUB_FUNCTION(LMGetKbdType)
MOSAIC_STUB_FUNCTION(ReceiveNextEvent)
MOSAIC_STUB_FUNCTION(RegisterEventHotKey)
MOSAIC_STUB_FUNCTION(ReleaseEvent)
MOSAIC_STUB_FUNCTION(RemoveEventHandler)
MOSAIC_STUB_FUNCTION(TISCopyCurrentASCIICapableKeyboardLayoutInputSource)
MOSAIC_STUB_FUNCTION(TISCopyCurrentKeyboardInputSource)
MOSAIC_STUB_FUNCTION(TISCopyCurrentKeyboardLayoutInputSource)
MOSAIC_STUB_FUNCTION(TISCreateASCIICapableInputSourceList)
MOSAIC_STUB_FUNCTION(TISGetInputSourceProperty)
MOSAIC_STUB_FUNCTION(TSMRemoveDocumentProperty)
MOSAIC_STUB_FUNCTION(TSMSetDocumentProperty)
MOSAIC_STUB_FUNCTION(UnregisterEventHotKey)

MOSAIC_STUB_FUNCTION(DADiskClaim)
MOSAIC_STUB_FUNCTION(DADiskCopyDescription)
MOSAIC_STUB_FUNCTION(DADiskCopyIOMedia)
MOSAIC_STUB_FUNCTION(DADiskCopyWholeDisk)
MOSAIC_STUB_FUNCTION(DADiskCreateFromBSDName)
MOSAIC_STUB_FUNCTION(DADiskEject)
MOSAIC_STUB_FUNCTION(DADiskUnclaim)
MOSAIC_STUB_FUNCTION(DADiskUnmount)
MOSAIC_STUB_FUNCTION(DADissenterCreate)
MOSAIC_STUB_FUNCTION(DADissenterGetStatus)
MOSAIC_STUB_FUNCTION(DADissenterGetStatusString)
MOSAIC_STUB_FUNCTION(DARegisterDiskAppearedCallback)
MOSAIC_STUB_FUNCTION(DARegisterDiskDescriptionChangedCallback)
MOSAIC_STUB_FUNCTION(DARegisterDiskDisappearedCallback)
MOSAIC_STUB_FUNCTION(DASessionCreate)
MOSAIC_STUB_FUNCTION(DASessionScheduleWithRunLoop)
MOSAIC_STUB_FUNCTION(DASessionUnscheduleFromRunLoop)

MOSAIC_STUB_FUNCTION(FFCreateDevice)
MOSAIC_STUB_FUNCTION(FFDeviceCreateEffect)
MOSAIC_STUB_FUNCTION(FFDeviceGetForceFeedbackCapabilities)
MOSAIC_STUB_FUNCTION(FFDeviceReleaseEffect)
MOSAIC_STUB_FUNCTION(FFEffectSetParameters)
MOSAIC_STUB_FUNCTION(FFEffectStart)
MOSAIC_STUB_FUNCTION(FFEffectStop)
MOSAIC_STUB_FUNCTION(FFIsForceFeedback)
MOSAIC_STUB_FUNCTION(FFReleaseDevice)
MOSAIC_STUB_FUNCTION(IOBluetoothPreferenceSetControllerPowerState)
MOSAIC_STUB_FUNCTION(CGLChoosePixelFormat)
MOSAIC_STUB_FUNCTION(CGLReleasePixelFormat)
MOSAIC_STUB_FUNCTION(SMJobBless)

MOSAIC_STUB_FUNCTION(cupsCancelJob2)
MOSAIC_STUB_FUNCTION(cupsCheckDestSupported)
MOSAIC_STUB_FUNCTION(cupsCopyDest)
MOSAIC_STUB_FUNCTION(cupsCopyDestInfo)
MOSAIC_STUB_FUNCTION(cupsDoRequest)
MOSAIC_STUB_FUNCTION(cupsEnumDests)
MOSAIC_STUB_FUNCTION(cupsFindDestDefault)
MOSAIC_STUB_FUNCTION(cupsFindDestSupported)
MOSAIC_STUB_FUNCTION(cupsFreeDestInfo)
MOSAIC_STUB_FUNCTION(cupsFreeDests)
MOSAIC_STUB_FUNCTION(cupsGetNamedDest)
MOSAIC_STUB_FUNCTION(cupsGetOption)
MOSAIC_STUB_FUNCTION(cupsGetResponse)
MOSAIC_STUB_FUNCTION(cupsLastError)
MOSAIC_STUB_FUNCTION(cupsLastErrorString)
MOSAIC_STUB_FUNCTION(cupsLocalizeDestValue)
MOSAIC_STUB_FUNCTION(cupsSendRequest)
MOSAIC_STUB_FUNCTION(cupsServer)
MOSAIC_STUB_FUNCTION(cupsUser)
MOSAIC_STUB_FUNCTION(cupsUserAgent)
MOSAIC_STUB_FUNCTION(cupsWriteRequestData)
MOSAIC_STUB_FUNCTION(httpClose)
MOSAIC_STUB_FUNCTION(httpConnect2)
MOSAIC_STUB_FUNCTION(ippAddBoolean)
MOSAIC_STUB_FUNCTION(ippAddCollection)
MOSAIC_STUB_FUNCTION(ippAddCollections)
MOSAIC_STUB_FUNCTION(ippAddInteger)
MOSAIC_STUB_FUNCTION(ippAddRange)
MOSAIC_STUB_FUNCTION(ippAddString)
MOSAIC_STUB_FUNCTION(ippAddStrings)
MOSAIC_STUB_FUNCTION(ippCopyAttribute)
MOSAIC_STUB_FUNCTION(ippDelete)
MOSAIC_STUB_FUNCTION(ippDeleteAttribute)
MOSAIC_STUB_FUNCTION(ippFindAttribute)
MOSAIC_STUB_FUNCTION(ippFirstAttribute)
MOSAIC_STUB_FUNCTION(ippGetCollection)
MOSAIC_STUB_FUNCTION(ippGetCount)
MOSAIC_STUB_FUNCTION(ippGetGroupTag)
MOSAIC_STUB_FUNCTION(ippGetInteger)
MOSAIC_STUB_FUNCTION(ippGetName)
MOSAIC_STUB_FUNCTION(ippGetRange)
MOSAIC_STUB_FUNCTION(ippGetResolution)
MOSAIC_STUB_FUNCTION(ippGetStatusCode)
MOSAIC_STUB_FUNCTION(ippGetString)
MOSAIC_STUB_FUNCTION(ippNew)
MOSAIC_STUB_FUNCTION(ippNewRequest)
MOSAIC_STUB_FUNCTION(ippNextAttribute)
MOSAIC_STUB_FUNCTION(ippPort)
MOSAIC_STUB_FUNCTION(ippSetVersion)
MOSAIC_STUB_FUNCTION(ippValidateAttributes)
MOSAIC_STUB_FUNCTION(pwgMediaForSize)

//
// OpenGL legacy surface. macOS guests that link OpenGL.framework are patched
// onto @rpath/M8.framework/M8 (the OpenGL alias of this framework). iOS has no
// OpenGL.framework at all, so every gl* entry point is provided here as an
// inert stub: the CGL context stubs above already make any actual rendering a
// no-op, and this keeps dyld from failing guest construction. Immediate-mode
// and double-precision variants are included because classic apps (e.g.
// memdbg) bind them even when they never draw.
//
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef unsigned short GLushort;
typedef float GLfloat;
typedef float GLclampf;
typedef double GLdouble;
typedef double GLclampd;
typedef void GLvoid;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
#pragma clang diagnostic ignored "-Wunused-parameter"

#define MOSAIC_GL_STUB(name, ...) \
    __attribute__((visibility("default"))) void name(__VA_ARGS__) { }
#define MOSAIC_GL_RET_STUB(ret, name, ...) \
    __attribute__((visibility("default"))) ret name(__VA_ARGS__) { return (ret)0; }

// Immediate mode and legacy raster
MOSAIC_GL_STUB(glBegin, GLenum)
MOSAIC_GL_STUB(glEnd)
MOSAIC_GL_STUB(glVertex2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex2fv, const GLfloat *)
MOSAIC_GL_STUB(glVertex3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex3fv, const GLfloat *)
MOSAIC_GL_STUB(glVertex4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex4d, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex4fv, const GLfloat *)
MOSAIC_GL_STUB(glColor3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glColor3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glColor3ub, GLubyte, GLubyte, GLubyte)
MOSAIC_GL_STUB(glColor3fv, const GLfloat *)
MOSAIC_GL_STUB(glColor4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glColor4d, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glColor4ub, GLubyte, GLubyte, GLubyte, GLubyte)
MOSAIC_GL_STUB(glColor4fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord1f, GLfloat)
MOSAIC_GL_STUB(glTexCoord1d, GLdouble)
MOSAIC_GL_STUB(glTexCoord1fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glTexCoord2fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glTexCoord3fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord4fv, const GLfloat *)
MOSAIC_GL_STUB(glNormal3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glNormal3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glNormal3fv, const GLfloat *)
MOSAIC_GL_STUB(glMultiTexCoord2f, GLenum, GLfloat, GLfloat)
MOSAIC_GL_STUB(glMultiTexCoord2d, GLenum, GLdouble, GLdouble)
MOSAIC_GL_STUB(glMultiTexCoord2fv, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glEdgeFlag, GLboolean)
MOSAIC_GL_STUB(glRectf, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRectd, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRasterPos2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRasterPos2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRasterPos3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRasterPos3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glBitmap, GLsizei, GLsizei, GLfloat, GLfloat, GLfloat, GLfloat, const GLubyte *)
MOSAIC_GL_STUB(glDrawPixels, GLsizei, GLsizei, GLenum, GLenum, const GLvoid *)
MOSAIC_GL_STUB(glPixelZoom, GLfloat, GLfloat)
MOSAIC_GL_STUB(glPolygonMode, GLenum, GLenum)
MOSAIC_GL_STUB(glLineStipple, GLint, GLushort)
MOSAIC_GL_STUB(glPolygonStipple, const GLubyte *)
MOSAIC_GL_STUB(glClearDepth, GLclampd)
MOSAIC_GL_STUB(glDepthRange, GLclampd, GLclampd)
MOSAIC_GL_STUB(glOrtho, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glFrustum, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glClipPlane, GLenum, const GLdouble *)
MOSAIC_GL_STUB(glGetClipPlane, GLenum, GLdouble *)
MOSAIC_GL_STUB(glTexGeni, GLenum, GLenum, GLint)
MOSAIC_GL_STUB(glTexGenfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glGetTexImage, GLenum, GLint, GLenum, GLenum, GLvoid *)

// Fixed-function pipeline (ES 1.x names) and vertex arrays
MOSAIC_GL_STUB(glMatrixMode, GLenum)
MOSAIC_GL_STUB(glLoadIdentity)
MOSAIC_GL_STUB(glLoadMatrixf, const GLfloat *)
MOSAIC_GL_STUB(glLoadMatrixd, const GLdouble *)
MOSAIC_GL_STUB(glMultMatrixf, const GLfloat *)
MOSAIC_GL_STUB(glMultMatrixd, const GLdouble *)
MOSAIC_GL_STUB(glPushMatrix)
MOSAIC_GL_STUB(glPopMatrix)
MOSAIC_GL_STUB(glTranslatef, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTranslated, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRotatef, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRotated, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glScalef, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glScaled, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glEnable, GLenum)
MOSAIC_GL_STUB(glDisable, GLenum)
MOSAIC_GL_STUB(glEnableClientState, GLenum)
MOSAIC_GL_STUB(glDisableClientState, GLenum)
MOSAIC_GL_STUB(glVertexPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glColorPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glTexCoordPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glNormalPointer, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glInterleavedArrays, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glShadeModel, GLenum)
MOSAIC_GL_STUB(glHint, GLenum, GLenum)
MOSAIC_GL_STUB(glFrontFace, GLenum)
MOSAIC_GL_STUB(glCullFace, GLenum)
MOSAIC_GL_STUB(glPolygonOffset, GLfloat, GLfloat)
MOSAIC_GL_STUB(glLineWidth, GLfloat)
MOSAIC_GL_STUB(glPointSize, GLfloat)
MOSAIC_GL_STUB(glPointParameterf, GLenum, GLfloat)
MOSAIC_GL_STUB(glPointParameterfv, GLenum, const GLfloat *)

// Blending, alpha, stencil, depth, lighting
MOSAIC_GL_STUB(glBlendFunc, GLenum, GLenum)
MOSAIC_GL_STUB(glBlendFuncSeparate, GLenum, GLenum, GLenum, GLenum)
MOSAIC_GL_STUB(glBlendColor, GLclampf, GLclampf, GLclampf, GLclampf)
MOSAIC_GL_STUB(glBlendEquation, GLenum)
MOSAIC_GL_STUB(glBlendEquationSeparate, GLenum, GLenum)
MOSAIC_GL_STUB(glAlphaFunc, GLenum, GLclampf)
MOSAIC_GL_STUB(glDepthFunc, GLenum)
MOSAIC_GL_STUB(glStencilFunc, GLenum, GLint, GLuint)
MOSAIC_GL_STUB(glStencilOp, GLenum, GLenum, GLenum)
MOSAIC_GL_STUB(glStencilFuncSeparate, GLenum, GLenum, GLint, GLuint)
MOSAIC_GL_STUB(glStencilOpSeparate, GLenum, GLenum, GLenum, GLenum)
MOSAIC_GL_STUB(glLogicOp, GLenum)
MOSAIC_GL_STUB(glColorMaterial, GLenum, GLenum)
MOSAIC_GL_STUB(glMaterialf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glMaterialfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glLightf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glLightfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glLightModelfv, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glClear, GLbitfield)
MOSAIC_GL_STUB(glClearColor, GLclampf, GLclampf, GLclampf, GLclampf)
MOSAIC_GL_STUB(glClearStencil, GLint)
MOSAIC_GL_STUB(glClearDepthf, GLclampf)
MOSAIC_GL_STUB(glColorMask, GLboolean, GLboolean, GLboolean, GLboolean)
MOSAIC_GL_STUB(glDepthMask, GLboolean)
MOSAIC_GL_STUB(glStencilMask, GLuint)
MOSAIC_GL_STUB(glViewport, GLint, GLint, GLsizei, GLsizei)
MOSAIC_GL_STUB(glScissor, GLint, GLint, GLsizei, GLsizei)

// Textures
MOSAIC_GL_STUB(glGenTextures, GLsizei, GLuint *)
MOSAIC_GL_STUB(glDeleteTextures, GLsizei, const GLuint *)
MOSAIC_GL_STUB(glBindTexture, GLenum, GLuint)
MOSAIC_GL_STUB(glActiveTexture, GLenum)
MOSAIC_GL_STUB(glClientActiveTexture, GLenum)
MOSAIC_GL_STUB(glTexImage1D, GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const GLvoid *)
MOSAIC_GL_STUB(glTexImage2D, GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const GLvoid *)
MOSAIC_GL_STUB(glTexSubImage2D, GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const GLvoid *)
MOSAIC_GL_STUB(glCopyTexImage2D, GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint)
MOSAIC_GL_STUB(glCopyTexSubImage2D, GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)
MOSAIC_GL_STUB(glTexParameteri, GLenum, GLenum, GLint)
MOSAIC_GL_STUB(glTexParameterf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glTexParameteriv, GLenum, GLenum, const GLint *)
MOSAIC_GL_STUB(glTexParameterfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glTexEnvi, GLenum, GLenum, GLint)
MOSAIC_GL_STUB(glTexEnvf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glTexEnviv, GLenum, GLenum, const GLint *)
MOSAIC_GL_STUB(glTexEnvfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glPixelStorei, GLenum, GLint)
MOSAIC_GL_STUB(glPixelStoref, GLenum, GLfloat)
MOSAIC_GL_STUB(glGenerateMipmap, GLenum)
MOSAIC_GL_STUB(glIsTexture, GLuint)
MOSAIC_GL_STUB(glGetTexParameteriv, GLenum, GLenum, GLint *)
MOSAIC_GL_STUB(glGetTexParameterfv, GLenum, GLenum, GLfloat *)
MOSAIC_GL_STUB(glGetTexLevelParameteriv, GLenum, GLint, GLenum, GLint *)
MOSAIC_GL_STUB(glGetTexLevelParameterfv, GLenum, GLint, GLenum, GLfloat *)

// Framebuffer objects and render buffers
MOSAIC_GL_STUB(glGenFramebuffers, GLsizei, GLuint *)
MOSAIC_GL_STUB(glBindFramebuffer, GLenum, GLuint)
MOSAIC_GL_STUB(glDeleteFramebuffers, GLsizei, const GLuint *)
MOSAIC_GL_STUB(glGenRenderbuffers, GLsizei, GLuint *)
MOSAIC_GL_STUB(glBindRenderbuffer, GLenum, GLuint)
MOSAIC_GL_STUB(glDeleteRenderbuffers, GLsizei, const GLuint *)
MOSAIC_GL_STUB(glRenderbufferStorage, GLenum, GLenum, GLsizei, GLsizei)
MOSAIC_GL_STUB(glFramebufferRenderbuffer, GLenum, GLenum, GLenum, GLuint)
MOSAIC_GL_STUB(glFramebufferTexture2D, GLenum, GLenum, GLenum, GLuint, GLint)
MOSAIC_GL_STUB(glGetRenderbufferParameteriv, GLenum, GLenum, GLint *)
MOSAIC_GL_STUB(glGetFramebufferAttachmentParameteriv, GLenum, GLenum, GLenum, GLint *)
MOSAIC_GL_RET_STUB(GLenum, glCheckFramebufferStatus, GLenum)
MOSAIC_GL_RET_STUB(GLboolean, glIsFramebuffer, GLuint)
MOSAIC_GL_RET_STUB(GLboolean, glIsRenderbuffer, GLuint)

// Queries, attributes and sync
MOSAIC_GL_STUB(glPushAttrib, GLbitfield)
MOSAIC_GL_STUB(glPopAttrib)
MOSAIC_GL_STUB(glPushClientAttrib, GLbitfield)
MOSAIC_GL_STUB(glPopClientAttrib)
MOSAIC_GL_STUB(glGetIntegerv, GLenum, GLint *)
MOSAIC_GL_STUB(glGetFloatv, GLenum, GLfloat *)
MOSAIC_GL_STUB(glGetBooleanv, GLenum, GLboolean *)
MOSAIC_GL_STUB(glGetDoublev, GLenum, GLdouble *)
MOSAIC_GL_STUB(glReadPixels, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, GLvoid *)
MOSAIC_GL_STUB(glCopyPixels, GLint, GLint, GLsizei, GLsizei, GLenum)
MOSAIC_GL_STUB(glFinish)
MOSAIC_GL_STUB(glFlush)
MOSAIC_GL_RET_STUB(GLenum, glGetError)
MOSAIC_GL_RET_STUB(GLboolean, glIsEnabled, GLenum)

const GLubyte* glGetString(GLenum name) {
    (void)name;
    // Safe static answer: guests often parse the vendor/version string.
    static const GLubyte mosaicGLString[] = "Mosaic OpenGL 1.0";
    return mosaicGLString;
}

#pragma clang diagnostic pop

#define MOSAIC_STUB_CONSTANT(name) \
    __attribute__((visibility("default"))) const void* name = NULL

MOSAIC_STUB_CONSTANT(kTISPropertyInputSourceID);
MOSAIC_STUB_CONSTANT(kTISPropertyUnicodeKeyLayoutData);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionDeviceModelKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionDeviceRevisionKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionDeviceVendorKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionMatchVolumeMountable);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionMediaBSDNameKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionMediaRemovableKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionMediaSizeKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionVolumeNameKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionVolumePathKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionVolumeUUIDKey);
MOSAIC_STUB_CONSTANT(kDADiskDescriptionWatchVolumePath);
MOSAIC_STUB_CONSTANT(kODAttributeTypeAllAttributes);
MOSAIC_STUB_CONSTANT(kODAttributeTypeAltSecurityIdentities);
MOSAIC_STUB_CONSTANT(kODAttributeTypeMetaRecordName);
MOSAIC_STUB_CONSTANT(kODAttributeTypeRecordName);
MOSAIC_STUB_CONSTANT(kODAttributeTypeStandardOnly);
MOSAIC_STUB_CONSTANT(kODAttributeTypeUniqueID);
MOSAIC_STUB_CONSTANT(kODRecordTypeGroups);
MOSAIC_STUB_CONSTANT(kODRecordTypeUsers);
MOSAIC_STUB_CONSTANT(kSMDomainSystemLaunchd);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoBoundingRect);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoContentRect);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoContentScale);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoDirtyRects);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoPresenterOverlayContentRect);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoScaleFactor);
MOSAIC_STUB_CONSTANT(SCStreamFrameInfoStatus);


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- funzioni stub (generate) ---- */
__attribute__((used, visibility("default"))) void* AECreateAppleEvent(void) { return 0; }
__attribute__((used, visibility("default"))) void* AECreateDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEDisposeDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEGetParamDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEInstallEventHandler(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEPutParamDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AERemoveEventHandler(void) { return 0; }
__attribute__((used, visibility("default"))) void* AESendMessage(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamGetLatestEventId(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamInvalidate(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamRelease(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamSetDispatchQueue(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamStart(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamStop(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventsGetCurrentEventId(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSOpenFromURLSpec(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSRegisterURL(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListCopySnapshot(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListInsertItemURL(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemCopyProperty(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemCopyResolvedURL(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemRemove(void) { return 0; }
__attribute__((used, visibility("default"))) void* MDItemCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* MDItemSetAttribute(void) { return 0; }
__attribute__((used, visibility("default"))) void* UCKeyTranslate(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_compile_string(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_create_params(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_free_params(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_free_profile(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_set_param(void) { return 0; }
/* ---- costanti stub (generate) ---- */
__attribute__((used, visibility("default"))) void* const _CSCheckFixDisable = 0;
__attribute__((used, visibility("default"))) void* const _LSSetApplicationLaunchServicesServerConnectionStatus = 0;
__attribute__((used, visibility("default"))) void* const _kLSOpenOptionBackgroundLaunchKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineDataURLKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineOriginURLKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeOtherDownload = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeWebDownload = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListItemLast = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListLoginItemHidden = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListSessionLoginItems = 0;
__attribute__((used, visibility("default"))) void* const kMDItemWhereFroms = 0;
// ===== GENERATED-STUB-BLOCK-END =====
