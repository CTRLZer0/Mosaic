/*
 * Mosaic - platform-neutral vector path model for retained scenes.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * AppKit/CoreGraphics and future Linux UI toolkits record drawing into these
 * path commands; SceneCompositor/SoftwareSceneRenderer rasterize them with the
 * same semantics on every host.
 */
#pragma once

#include <cstdint>
#include <vector>

namespace mosaic::graphics {

struct SceneAffineTransform {
    double a = 1.0;
    double b = 0.0;
    double c = 0.0;
    double d = 1.0;
    double tx = 0.0;
    double ty = 0.0;

    bool isIdentity() const {
        return a == 1.0 && b == 0.0 && c == 0.0 && d == 1.0 && tx == 0.0 &&
               ty == 0.0;
    }
};

struct ScenePathCommand {
    enum class Type : uint8_t { MoveTo, LineTo, QuadTo, CubicTo, Close };
    Type type = Type::MoveTo;
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    double x3 = 0.0;
    double y3 = 0.0;
};

struct ScenePath {
    std::vector<ScenePathCommand> commands;

    bool empty() const { return commands.empty(); }

    ScenePath& moveTo(double x, double y) {
        ScenePathCommand command;
        command.type = ScenePathCommand::Type::MoveTo;
        command.x1 = x;
        command.y1 = y;
        commands.push_back(command);
        return *this;
    }

    ScenePath& lineTo(double x, double y) {
        ScenePathCommand command;
        command.type = ScenePathCommand::Type::LineTo;
        command.x1 = x;
        command.y1 = y;
        commands.push_back(command);
        return *this;
    }

    ScenePath& quadTo(double controlX, double controlY, double x, double y) {
        ScenePathCommand command;
        command.type = ScenePathCommand::Type::QuadTo;
        command.x1 = controlX;
        command.y1 = controlY;
        command.x2 = x;
        command.y2 = y;
        commands.push_back(command);
        return *this;
    }

    ScenePath& cubicTo(double control1X, double control1Y, double control2X,
                       double control2Y, double x, double y) {
        ScenePathCommand command;
        command.type = ScenePathCommand::Type::CubicTo;
        command.x1 = control1X;
        command.y1 = control1Y;
        command.x2 = control2X;
        command.y2 = control2Y;
        command.x3 = x;
        command.y3 = y;
        commands.push_back(command);
        return *this;
    }

    ScenePath& close() {
        ScenePathCommand command;
        command.type = ScenePathCommand::Type::Close;
        commands.push_back(command);
        return *this;
    }

    ScenePath& addRect(double x, double y, double width, double height) {
        if (width <= 0.0 || height <= 0.0) return *this;
        moveTo(x, y);
        lineTo(x + width, y);
        lineTo(x + width, y + height);
        lineTo(x, y + height);
        close();
        return *this;
    }

    ScenePath& addEllipse(double x, double y, double width, double height) {
        if (width <= 0.0 || height <= 0.0) return *this;
        constexpr double kKappa = 0.5522847498307936;
        const double rx = width * 0.5;
        const double ry = height * 0.5;
        const double cx = x + rx;
        const double cy = y + ry;
        const double ox = rx * kKappa;
        const double oy = ry * kKappa;
        moveTo(cx + rx, cy);
        cubicTo(cx + rx, cy + oy, cx + ox, cy + ry, cx, cy + ry);
        cubicTo(cx - ox, cy + ry, cx - rx, cy + oy, cx - rx, cy);
        cubicTo(cx - rx, cy - oy, cx - ox, cy - ry, cx, cy - ry);
        cubicTo(cx + ox, cy - ry, cx + rx, cy - oy, cx + rx, cy);
        close();
        return *this;
    }
};

}  // namespace mosaic::graphics
