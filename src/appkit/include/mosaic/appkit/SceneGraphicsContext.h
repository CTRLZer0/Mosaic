/*
 * Mosaic - stateful scene graphics context shared by AppKit/CoreGraphics.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * This is the bridge between guest CoreGraphics/AppKit drawing calls and the
 * portable retained scene graph. Windows and future Linux hosts record shapes
 * here and submit them to the active PlatformWindowPresenter, so drawing and
 * rasterization semantics stay identical across hosts.
 */
#pragma once

#include <cstdint>
#include <string_view>

#include <mosaic/graphics/SceneGraph.h>
#include <mosaic/graphics/ScenePath.h>

namespace mosaic::appkit {

using SceneGraphicsContext = uint64_t;
using SceneGraphicsPath = uint64_t;
using SceneGraphicsColor = uint64_t;

constexpr SceneGraphicsContext kInvalidSceneGraphicsContext = 0;
constexpr SceneGraphicsPath kInvalidSceneGraphicsPath = 0;
constexpr SceneGraphicsColor kInvalidSceneGraphicsColor = 0;

SceneGraphicsColor createSceneGraphicsColor(double red, double green,
                                            double blue, double alpha);
void retainSceneGraphicsColor(SceneGraphicsColor color);
void releaseSceneGraphicsColor(SceneGraphicsColor color);
bool getSceneGraphicsColorComponents(SceneGraphicsColor color,
                                     double components[4]);

SceneGraphicsContext createSceneGraphicsContext();
void retainSceneGraphicsContext(SceneGraphicsContext context);
void releaseSceneGraphicsContext(SceneGraphicsContext context);
bool sceneGraphicsContextExists(SceneGraphicsContext context);

// Thread-local active drawing context. AppKit installs the NSGraphicsContext
// backing handle while invoking guest drawRect:/NSString drawing so the
// Foundation/AppKit text bridges record into the same scene target without
// host-specific global state.
void setCurrentSceneGraphicsContext(SceneGraphicsContext context);
SceneGraphicsContext currentSceneGraphicsContext();

// Binds the context to a presenter view (scene node or top-level window
// surface). Non-flipped AppKit views receive a bottom-left origin transform
// mapped into the top-left scene coordinate system.
void setSceneGraphicsContextTarget(SceneGraphicsContext context,
                                   void* platformView, double viewHeight,
                                   bool viewIsFlipped);

void saveSceneGraphicsState(SceneGraphicsContext context);
void restoreSceneGraphicsState(SceneGraphicsContext context);
void setSceneGraphicsFillColor(SceneGraphicsContext context, double red,
                               double green, double blue, double alpha);
void setSceneGraphicsStrokeColor(SceneGraphicsContext context, double red,
                                 double green, double blue, double alpha);
void setSceneGraphicsLineWidth(SceneGraphicsContext context, double width);
void setSceneGraphicsAlpha(SceneGraphicsContext context, double alpha);

// Clips subsequent scene submissions to the intersection of the current clip
// and the rectangle transformed by the context's current CTM. Save/restore
// state includes the clip rectangle.
void clipSceneGraphicsRect(SceneGraphicsContext context, double x, double y,
                           double width, double height);
void resetSceneGraphicsClip(SceneGraphicsContext context);
bool getSceneGraphicsClipRect(SceneGraphicsContext context,
                              double rect[4]);

void setSceneGraphicsTransform(SceneGraphicsContext context, double a,
                               double b, double c, double d, double tx,
                               double ty);
void concatenateSceneGraphicsTransform(SceneGraphicsContext context, double a,
                                       double b, double c, double d, double tx,
                                       double ty);
void getSceneGraphicsTransform(SceneGraphicsContext context, double& a,
                               double& b, double& c, double& d, double& tx,
                               double& ty);
void translateSceneGraphics(SceneGraphicsContext context, double tx, double ty);
void scaleSceneGraphics(SceneGraphicsContext context, double sx, double sy);
void rotateSceneGraphics(SceneGraphicsContext context, double radians);

void beginSceneGraphicsPath(SceneGraphicsContext context);
void moveSceneGraphicsPathTo(SceneGraphicsContext context, double x, double y);
void addSceneGraphicsLineTo(SceneGraphicsContext context, double x, double y);
void addSceneGraphicsQuadTo(SceneGraphicsContext context, double controlX,
                            double controlY, double x, double y);
void addSceneGraphicsCurveTo(SceneGraphicsContext context, double control1X,
                             double control1Y, double control2X,
                             double control2Y, double x, double y);
void addSceneGraphicsRect(SceneGraphicsContext context, double x, double y,
                          double width, double height);
void addSceneGraphicsEllipse(SceneGraphicsContext context, double x, double y,
                             double width, double height);
void addSceneGraphicsPath(SceneGraphicsContext context,
                          const graphics::ScenePath& path);
void addSceneGraphicsPathRef(SceneGraphicsContext context,
                             SceneGraphicsPath path);
void closeSceneGraphicsPath(SceneGraphicsContext context);
void clearSceneGraphicsPath(SceneGraphicsContext context);
graphics::ScenePath copySceneGraphicsPath(SceneGraphicsContext context);

void fillSceneGraphicsPath(SceneGraphicsContext context, bool evenOdd);
void strokeSceneGraphicsPath(SceneGraphicsContext context);
void fillSceneGraphicsRect(SceneGraphicsContext context, double x, double y,
                           double width, double height);
void strokeSceneGraphicsRect(SceneGraphicsContext context, double x, double y,
                             double width, double height);
void fillSceneGraphicsEllipse(SceneGraphicsContext context, double x, double y,
                              double width, double height);
void strokeSceneGraphicsEllipse(SceneGraphicsContext context, double x,
                                double y, double width, double height);

// Appends a single-line text run using the context's current transform.
// Coordinates use the context's user space (top-left of the line box), and
// the color is combined with the current global alpha.
void drawSceneGraphicsText(SceneGraphicsContext context,
                           std::string_view utf8, double x, double y,
                           double fontSize, double red, double green,
                           double blue, double alpha,
                           std::string_view fontFamily = {},
                           int fontWeight = 400);

SceneGraphicsPath createSceneGraphicsPath();
void retainSceneGraphicsPath(SceneGraphicsPath path);
void releaseSceneGraphicsPath(SceneGraphicsPath path);
bool sceneGraphicsPathExists(SceneGraphicsPath path);
void scenePathMoveTo(SceneGraphicsPath path, double x, double y);
void scenePathAddLineTo(SceneGraphicsPath path, double x, double y);
void scenePathAddQuadTo(SceneGraphicsPath path, double controlX,
                                double controlY, double x, double y);
void scenePathAddCurveTo(SceneGraphicsPath path, double control1X,
                                 double control1Y, double control2X,
                                 double control2Y, double x, double y);
void scenePathAddRect(SceneGraphicsPath path, double x, double y,
                              double width, double height);
void scenePathAddEllipse(SceneGraphicsPath path, double x, double y,
                                 double width, double height);
void scenePathClose(SceneGraphicsPath path);
bool scenePathCopy(SceneGraphicsPath path, graphics::ScenePath& out);
bool sceneGraphicsPathIsEmpty(SceneGraphicsPath path);
void appendSceneGraphicsPathRef(SceneGraphicsPath destination,
                                SceneGraphicsPath source);
void assignSceneGraphicsPath(SceneGraphicsPath destination,
                             const graphics::ScenePath& path);

}  // namespace mosaic::appkit
