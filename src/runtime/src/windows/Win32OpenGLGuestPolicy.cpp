// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32OpenGLGuestPolicy.h"
#include "Win32ProviderMemory.h"

#if defined(_WIN32) || defined(MOSAIC_TEST_WIN32_OPENGL_POLICY)

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <GL/gl.h>
#include <Windows.h>
#else
#include <OpenGL/gl.h>
#endif

#include <cstring>
#include <limits>
#include <optional>
#include <string>

namespace mosaic::runtime::detail {
namespace {

core::Status invalidLegacyPointer(std::string_view symbol, std::string_view reason) {
    return core::Status::error(core::StatusCode::InvalidArgument,
                               "M8 OpenGL " + std::string(symbol) +
                                   " pointer is unsafe: " + std::string(reason));
}

core::Status unsupportedLegacyPointer(std::string_view symbol, std::string_view reason) {
    return core::Status::error(core::StatusCode::Unsupported,
                               "M8 OpenGL " + std::string(symbol) +
                                   " pointer policy is unsupported: " + std::string(reason));
}

bool checkedMultiply(size_t left, size_t right, size_t& result) {
    if (left != 0 && right > std::numeric_limits<size_t>::max() / left)
        return false;
    result = left * right;
    return true;
}

bool checkedAdd(size_t left, size_t right, size_t& result) {
    if (right > std::numeric_limits<size_t>::max() - left)
        return false;
    result = left + right;
    return true;
}

bool checkedGuestAdd(uint64_t address, size_t offset, uint64_t& result) {
    if (offset > UINT64_MAX - address)
        return false;
    result = address + static_cast<uint64_t>(offset);
    return true;
}

bool rawGPR(const exec::AArch64GuestServiceCallFrame& frame, size_t index, uint64_t& value) {
    if (index < frame.generalPurpose.size()) {
        value = frame.generalPurpose[index];
        return true;
    }
    const size_t stackIndex = index - frame.generalPurpose.size();
    size_t byteOffset = 0;
    if (!checkedMultiply(stackIndex, sizeof(uint64_t), byteOffset))
        return false;
    uint64_t address = 0;
    if (!checkedGuestAdd(frame.stackPointer, byteOffset, address))
        return false;
    const auto* bytes = readableGuestBytes(frame, address, sizeof(value));
    if (bytes == nullptr)
        return false;
    std::memcpy(&value, bytes, sizeof(value));
    return true;
}

std::optional<size_t> queryElementCount(uint32_t pname) {
    switch (pname) {
    case GL_MODELVIEW_MATRIX:
    case GL_PROJECTION_MATRIX:
    case GL_TEXTURE_MATRIX:
        return 16;
    case GL_ACCUM_CLEAR_VALUE:
    case GL_COLOR_CLEAR_VALUE:
    case GL_COLOR_WRITEMASK:
    case GL_CURRENT_COLOR:
    case GL_CURRENT_RASTER_COLOR:
    case GL_CURRENT_RASTER_POSITION:
    case GL_CURRENT_RASTER_TEXTURE_COORDS:
    case GL_CURRENT_TEXTURE_COORDS:
    case GL_FOG_COLOR:
    case GL_LIGHT_MODEL_AMBIENT:
    case GL_SCISSOR_BOX:
    case GL_VIEWPORT:
#ifdef GL_MAP2_GRID_DOMAIN
    case GL_MAP2_GRID_DOMAIN:
#endif
        return 4;
    case GL_CURRENT_NORMAL:
        return 3;
    case GL_DEPTH_RANGE:
    case GL_LINE_WIDTH_RANGE:
    case GL_MAX_VIEWPORT_DIMS:
    case GL_POINT_SIZE_RANGE:
    case GL_POLYGON_MODE:
#ifdef GL_MAP1_GRID_DOMAIN
    case GL_MAP1_GRID_DOMAIN:
#endif
#ifdef GL_MAP2_GRID_SEGMENTS
    case GL_MAP2_GRID_SEGMENTS:
#endif
        return 2;
    default:
        return std::nullopt;
    }
}

std::optional<size_t> fogParameterCount(uint32_t pname) {
    switch (pname) {
    case GL_FOG_COLOR:
        return 4;
    case GL_FOG_MODE:
    case GL_FOG_DENSITY:
    case GL_FOG_START:
    case GL_FOG_END:
    case GL_FOG_INDEX:
        return 1;
    default:
        return std::nullopt;
    }
}

std::optional<size_t> lightParameterCount(uint32_t pname) {
    switch (pname) {
    case GL_AMBIENT:
    case GL_DIFFUSE:
    case GL_SPECULAR:
    case GL_POSITION:
        return 4;
    case GL_SPOT_DIRECTION:
        return 3;
    case GL_SPOT_EXPONENT:
    case GL_SPOT_CUTOFF:
    case GL_CONSTANT_ATTENUATION:
    case GL_LINEAR_ATTENUATION:
    case GL_QUADRATIC_ATTENUATION:
        return 1;
    default:
        return std::nullopt;
    }
}

std::optional<size_t> lightModelParameterCount(uint32_t pname) {
    switch (pname) {
    case GL_LIGHT_MODEL_AMBIENT:
        return 4;
    case GL_LIGHT_MODEL_LOCAL_VIEWER:
    case GL_LIGHT_MODEL_TWO_SIDE:
        return 1;
    default:
        return std::nullopt;
    }
}

std::optional<size_t> materialParameterCount(uint32_t pname) {
    switch (pname) {
    case GL_AMBIENT:
    case GL_DIFFUSE:
    case GL_SPECULAR:
    case GL_EMISSION:
    case GL_AMBIENT_AND_DIFFUSE:
        return 4;
    case GL_COLOR_INDEXES:
        return 3;
    case GL_SHININESS:
        return 1;
    default:
        return std::nullopt;
    }
}

std::optional<size_t> texEnvParameterCount(uint32_t pname) {
    switch (pname) {
    case GL_TEXTURE_ENV_COLOR:
        return 4;
    case GL_TEXTURE_ENV_MODE:
        return 1;
    default:
        return std::nullopt;
    }
}

std::optional<size_t> texGenParameterCount(uint32_t pname) {
    switch (pname) {
    case GL_OBJECT_PLANE:
    case GL_EYE_PLANE:
        return 4;
    case GL_TEXTURE_GEN_MODE:
        return 1;
    default:
        return std::nullopt;
    }
}

std::optional<size_t> clientComponentBytes(uint32_t type) {
    switch (type) {
    case GL_SHORT:
        return sizeof(int16_t);
    case GL_INT:
        return sizeof(int32_t);
    case GL_FLOAT:
        return sizeof(float);
    case GL_DOUBLE:
        return sizeof(double);
    default:
        return std::nullopt;
    }
}

std::optional<size_t> pixelFormatComponents(uint32_t format) {
    switch (format) {
    case GL_COLOR_INDEX:
    case GL_STENCIL_INDEX:
    case GL_DEPTH_COMPONENT:
    case GL_RED:
    case GL_GREEN:
    case GL_BLUE:
    case GL_ALPHA:
    case GL_LUMINANCE:
        return 1;
    case GL_LUMINANCE_ALPHA:
        return 2;
    case GL_RGB:
    case 0x80E0U:
        return 3; // GL_BGR
    case GL_RGBA:
    case 0x80E1U:
        return 4; // GL_BGRA
    default:
        return std::nullopt;
    }
}

std::optional<size_t> packedPixelBytes(uint32_t type) {
    switch (type) {
    case 0x8032U: // GL_UNSIGNED_BYTE_3_3_2
    case 0x8362U: // GL_UNSIGNED_BYTE_2_3_3_REV
        return 1;
    case 0x8033U: // GL_UNSIGNED_SHORT_4_4_4_4
    case 0x8034U: // GL_UNSIGNED_SHORT_5_5_5_1
    case 0x8363U: // GL_UNSIGNED_SHORT_5_6_5
    case 0x8364U: // GL_UNSIGNED_SHORT_5_6_5_REV
    case 0x8365U: // GL_UNSIGNED_SHORT_4_4_4_4_REV
    case 0x8366U: // GL_UNSIGNED_SHORT_1_5_5_5_REV
        return 2;
    case 0x8035U: // GL_UNSIGNED_INT_8_8_8_8
    case 0x8036U: // GL_UNSIGNED_INT_10_10_10_2
    case 0x8367U: // GL_UNSIGNED_INT_8_8_8_8_REV
    case 0x8368U: // GL_UNSIGNED_INT_2_10_10_10_REV
        return 4;
    default:
        return std::nullopt;
    }
}

std::optional<size_t> scalarPixelBytes(uint32_t type) {
    switch (type) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE:
        return 1;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
        return 2;
    case GL_INT:
    case GL_UNSIGNED_INT:
    case GL_FLOAT:
        return 4;
    default:
        return std::nullopt;
    }
}

bool alignedRowStorage(size_t rowBytes, size_t rows, size_t alignment, size_t& total) {
    if (rows == 0 || rowBytes == 0) {
        total = 0;
        return true;
    }
    if (alignment == 0 || (alignment & (alignment - 1U)) != 0)
        return false;
    size_t stride = 0;
    if (!checkedAdd(rowBytes, alignment - 1U, stride))
        return false;
    stride &= ~(alignment - 1U);
    size_t preceding = 0;
    if (!checkedMultiply(stride, rows - 1, preceding))
        return false;
    return checkedAdd(preceding, rowBytes, total);
}

std::optional<size_t> pixelStorageBytes(int32_t width, int32_t height, uint32_t format,
                                        uint32_t type, size_t alignment) {
    if (width < 0 || height < 0)
        return std::nullopt;
    if (width == 0 || height == 0)
        return size_t{0};
    size_t rowBytes = 0;
    if (type == GL_BITMAP) {
        const auto components = pixelFormatComponents(format);
        if (!components || *components != 1)
            return std::nullopt;
        const size_t pixels = static_cast<size_t>(width);
        if (pixels > std::numeric_limits<size_t>::max() - 7)
            return std::nullopt;
        rowBytes = (pixels + 7) / 8;
    } else if (const auto packed = packedPixelBytes(type)) {
        if (!checkedMultiply(static_cast<size_t>(width), *packed, rowBytes))
            return std::nullopt;
    } else {
        const auto components = pixelFormatComponents(format);
        const auto scalar = scalarPixelBytes(type);
        size_t bytesPerPixel = 0;
        if (!components || !scalar || !checkedMultiply(*components, *scalar, bytesPerPixel) ||
            !checkedMultiply(static_cast<size_t>(width), bytesPerPixel, rowBytes)) {
            return std::nullopt;
        }
    }
    size_t total = 0;
    if (!alignedRowStorage(rowBytes, static_cast<size_t>(height), alignment, total))
        return std::nullopt;
    return total;
}

core::Status validateGuestSpan(const exec::AArch64GuestServiceCallFrame& frame,
                               std::string_view symbol, uint64_t address, size_t bytes,
                               exec::GuestMemoryAccess access, bool allowNull = false) {
    if (bytes == 0)
        return core::Status::ok();
    if (address == 0) {
        return allowNull ? core::Status::ok() : invalidLegacyPointer(symbol, "null pointer");
    }
    const uint8_t* mapped = nullptr;
    if (access == exec::GuestMemoryAccess::Read)
        mapped = readableGuestBytes(frame, address, bytes);
    else if (access == exec::GuestMemoryAccess::Write)
        mapped = writableGuestBytes(frame, address, bytes);
    if (mapped == nullptr)
        return invalidLegacyPointer(symbol, "buffer exceeds one mapped guest region");
    return core::Status::ok();
}

core::Status validateCountedElements(const exec::AArch64GuestServiceCallFrame& frame,
                                     std::string_view symbol, uint64_t countRaw, uint64_t address,
                                     size_t elementBytes, exec::GuestMemoryAccess access) {
    const int32_t count = static_cast<int32_t>(countRaw);
    if (count < 0)
        return invalidLegacyPointer(symbol, "negative element count");
    size_t bytes = 0;
    if (!checkedMultiply(static_cast<size_t>(count), elementBytes, bytes))
        return invalidLegacyPointer(symbol, "element count overflows host size");
    return validateGuestSpan(frame, symbol, address, bytes, access);
}

core::Status configureClientArray(const exec::AArch64GuestServiceCallFrame& frame,
                                  std::string_view symbol, Win32OpenGLClientArrayBinding& binding,
                                  int32_t size, uint32_t type, int32_t stride, uint64_t address,
                                  int32_t minimumSize) {
    if (size < minimumSize || size > 4 || stride < 0)
        return invalidLegacyPointer(symbol, "invalid client-array shape");
    const auto component = clientComponentBytes(type);
    size_t elementBytes = 0;
    if (!component || !checkedMultiply(static_cast<size_t>(size), *component, elementBytes))
        return unsupportedLegacyPointer(symbol, "unsupported client-array element type");
    const size_t effectiveStride = stride == 0 ? elementBytes : static_cast<size_t>(stride);
    uintptr_t hostAddress = 0;
    if (address != 0) {
        const auto* mapped = readableGuestBytes(frame, address, elementBytes);
        if (mapped == nullptr)
            return invalidLegacyPointer(symbol, "client-array element is out of bounds");
        hostAddress = reinterpret_cast<uintptr_t>(mapped);
    }
    binding.guestAddress = address;
    binding.hostAddress = hostAddress;
    binding.elementBytes = elementBytes;
    binding.stride = effectiveStride;
    return core::Status::ok();
}

core::Status validateClientArrayDraw(const exec::AArch64GuestServiceCallFrame& frame,
                                     std::string_view symbol,
                                     const Win32OpenGLClientArrayBinding& binding, int32_t first,
                                     int32_t count) {
    if (!binding.enabled || count == 0)
        return core::Status::ok();
    if (first < 0 || count < 0)
        return invalidLegacyPointer(symbol, "negative draw range");
    if (binding.guestAddress == 0 || binding.hostAddress == 0)
        return invalidLegacyPointer(symbol, "enabled client array has a null pointer");
    size_t firstOffset = 0;
    size_t lastOffset = 0;
    size_t total = 0;
    if (!checkedMultiply(static_cast<size_t>(first), binding.stride, firstOffset) ||
        !checkedMultiply(static_cast<size_t>(count - 1), binding.stride, lastOffset) ||
        !checkedAdd(lastOffset, binding.elementBytes, total)) {
        return invalidLegacyPointer(symbol, "client-array range overflows host size");
    }
    uint64_t start = 0;
    if (!checkedGuestAdd(binding.guestAddress, firstOffset, start))
        return invalidLegacyPointer(symbol, "client-array address overflows guest space");
    const auto* mapped = readableGuestBytes(frame, start, total);
    if (mapped == nullptr)
        return invalidLegacyPointer(symbol, "client-array draw exceeds guest memory");
    if (reinterpret_cast<uintptr_t>(mapped) != binding.hostAddress + firstOffset)
        return invalidLegacyPointer(symbol, "client-array mapping changed after pointer setup");
    return core::Status::ok();
}

} // namespace

core::Status validateWin32OpenGLGuestCall(std::string_view symbol,
                                          const exec::AArch64GuestServiceCallFrame& frame,
                                          bool hasPointerArguments,
                                          Win32OpenGLGuestPolicyState& policy) {
    auto gpr = [&](size_t index, uint64_t& value) -> core::Status {
        return rawGPR(frame, index, value)
                   ? core::Status::ok()
                   : invalidLegacyPointer(symbol, "argument register/stack slot is unmapped");
    };
    auto fixed = [&](size_t index, size_t bytes, exec::GuestMemoryAccess access,
                     bool allowNull = false) -> core::Status {
        uint64_t address = 0;
        auto status = gpr(index, address);
        return status ? validateGuestSpan(frame, symbol, address, bytes, access, allowNull)
                      : status;
    };

    if (symbol == "glPixelStorei") {
        uint64_t pnameRaw = 0, paramRaw = 0;
        auto status = gpr(0, pnameRaw);
        if (!status)
            return status;
        status = gpr(1, paramRaw);
        if (!status)
            return status;
        const uint32_t pname = static_cast<uint32_t>(pnameRaw);
        const int32_t param = static_cast<int32_t>(paramRaw);
        if (pname == GL_PACK_ALIGNMENT || pname == GL_UNPACK_ALIGNMENT) {
            if (param != 1 && param != 2 && param != 4 && param != 8)
                return invalidLegacyPointer(symbol, "invalid pixel alignment");
            auto& alignment =
                pname == GL_PACK_ALIGNMENT ? policy.packAlignment : policy.unpackAlignment;
            alignment = static_cast<size_t>(param);
        }
        if (pname == GL_PACK_ROW_LENGTH || pname == GL_PACK_SKIP_ROWS ||
            pname == GL_PACK_SKIP_PIXELS || pname == GL_UNPACK_ROW_LENGTH ||
            pname == GL_UNPACK_SKIP_ROWS || pname == GL_UNPACK_SKIP_PIXELS) {
            if (param != 0)
                return unsupportedLegacyPointer(
                    symbol, "non-zero row-length/skip state is not bounded yet");
        }
        return core::Status::ok();
    }
    if (symbol == "glEnableClientState" || symbol == "glDisableClientState") {
        uint64_t capRaw = 0;
        auto status = gpr(0, capRaw);
        if (!status)
            return status;
        const uint32_t cap = static_cast<uint32_t>(capRaw);
        const bool enabled = symbol == "glEnableClientState";
        if (cap == GL_VERTEX_ARRAY)
            policy.vertexArray.enabled = enabled;
        else if (cap == GL_TEXTURE_COORD_ARRAY)
            policy.texCoordArray.enabled = enabled;
        else if (enabled)
            return unsupportedLegacyPointer(symbol, "unsupported client-array kind");
        return core::Status::ok();
    }
    if (symbol == "glDrawArrays") {
        uint64_t firstRaw = 0, countRaw = 0;
        auto status = gpr(1, firstRaw);
        if (!status)
            return status;
        status = gpr(2, countRaw);
        if (!status)
            return status;
        const int32_t first = static_cast<int32_t>(firstRaw);
        const int32_t count = static_cast<int32_t>(countRaw);
        status = validateClientArrayDraw(frame, symbol, policy.vertexArray, first, count);
        if (!status)
            return status;
        return validateClientArrayDraw(frame, symbol, policy.texCoordArray, first, count);
    }

    if (!hasPointerArguments)
        return core::Status::ok();

    if (symbol == "glColor3fv")
        return fixed(0, 3 * sizeof(float), exec::GuestMemoryAccess::Read);
    if (symbol == "glColor3ubv")
        return fixed(0, 3, exec::GuestMemoryAccess::Read);
    if (symbol == "glClipPlane")
        return fixed(1, 4 * sizeof(double), exec::GuestMemoryAccess::Read);
    if (symbol == "glLoadMatrixd")
        return fixed(0, 16 * sizeof(double), exec::GuestMemoryAccess::Read);
    if (symbol == "glLoadMatrixf" || symbol == "glMultMatrixf")
        return fixed(0, 16 * sizeof(float), exec::GuestMemoryAccess::Read);
    if (symbol == "glNormal3fv" || symbol == "glVertex3fv")
        return fixed(0, 3 * sizeof(float), exec::GuestMemoryAccess::Read);
    if (symbol == "glTexCoord2fv" || symbol == "glVertex2fv")
        return fixed(0, 2 * sizeof(float), exec::GuestMemoryAccess::Read);
    if (symbol == "glTexCoord3fv")
        return fixed(0, 3 * sizeof(float), exec::GuestMemoryAccess::Read);
    if (symbol == "glTexCoord4fv" || symbol == "glVertex4fv")
        return fixed(0, 4 * sizeof(float), exec::GuestMemoryAccess::Read);
    if (symbol == "glPolygonStipple")
        return fixed(0, 128, exec::GuestMemoryAccess::Read);

    if (symbol == "glDeleteTextures" || symbol == "glGenTextures") {
        uint64_t count = 0, address = 0;
        auto status = gpr(0, count);
        if (!status)
            return status;
        status = gpr(1, address);
        if (!status)
            return status;
        return validateCountedElements(frame, symbol, count, address, sizeof(uint32_t),
                                       symbol == "glGenTextures" ? exec::GuestMemoryAccess::Write
                                                                 : exec::GuestMemoryAccess::Read);
    }
    if (symbol == "glPixelMapfv" || symbol == "glPixelMapuiv") {
        uint64_t count = 0, address = 0;
        auto status = gpr(1, count);
        if (!status)
            return status;
        status = gpr(2, address);
        if (!status)
            return status;
        return validateCountedElements(frame, symbol, count, address, sizeof(uint32_t),
                                       exec::GuestMemoryAccess::Read);
    }
    if (symbol == "glGetTexLevelParameteriv")
        return fixed(3, sizeof(int32_t), exec::GuestMemoryAccess::Write);

    if (symbol == "glGetBooleanv" || symbol == "glGetFloatv" || symbol == "glGetDoublev") {
        uint64_t pnameRaw = 0, address = 0;
        auto status = gpr(0, pnameRaw);
        if (!status)
            return status;
        status = gpr(1, address);
        if (!status)
            return status;
        const auto count = queryElementCount(static_cast<uint32_t>(pnameRaw));
        const size_t element = symbol == "glGetBooleanv"
                                   ? 1
                                   : (symbol == "glGetFloatv" ? sizeof(float) : sizeof(double));
        size_t bytes = 0;
        if (!count || !checkedMultiply(*count, element, bytes))
            return unsupportedLegacyPointer(symbol, "query result size is unknown");
        return validateGuestSpan(frame, symbol, address, bytes, exec::GuestMemoryAccess::Write);
    }

    auto parameterVector = [&](size_t pnameIndex, size_t pointerIndex,
                               auto counter) -> core::Status {
        uint64_t pnameRaw = 0, address = 0;
        auto status = gpr(pnameIndex, pnameRaw);
        if (!status)
            return status;
        status = gpr(pointerIndex, address);
        if (!status)
            return status;
        const auto count = counter(static_cast<uint32_t>(pnameRaw));
        size_t bytes = 0;
        if (!count || !checkedMultiply(*count, sizeof(float), bytes))
            return unsupportedLegacyPointer(symbol, "parameter vector size is unknown");
        return validateGuestSpan(frame, symbol, address, bytes, exec::GuestMemoryAccess::Read);
    };
    if (symbol == "glFogfv")
        return parameterVector(0, 1, fogParameterCount);
    if (symbol == "glLightfv")
        return parameterVector(1, 2, lightParameterCount);
    if (symbol == "glLightModelfv")
        return parameterVector(0, 1, lightModelParameterCount);
    if (symbol == "glMaterialfv")
        return parameterVector(1, 2, materialParameterCount);
    if (symbol == "glTexEnvfv")
        return parameterVector(1, 2, texEnvParameterCount);
    if (symbol == "glTexGenfv")
        return parameterVector(1, 2, texGenParameterCount);

    if (symbol == "glBitmap") {
        uint64_t widthRaw = 0, heightRaw = 0, address = 0;
        auto status = gpr(0, widthRaw);
        if (!status)
            return status;
        status = gpr(1, heightRaw);
        if (!status)
            return status;
        status = gpr(2, address);
        if (!status)
            return status;
        const int32_t width = static_cast<int32_t>(widthRaw);
        const int32_t height = static_cast<int32_t>(heightRaw);
        if (width < 0 || height < 0)
            return invalidLegacyPointer(symbol, "negative bitmap extent");
        const size_t rowBytes = (static_cast<size_t>(width) + 7U) / 8U;
        size_t bytes = 0;
        if (!alignedRowStorage(rowBytes, static_cast<size_t>(height), policy.unpackAlignment,
                               bytes))
            return invalidLegacyPointer(symbol, "bitmap size overflows host size");
        return validateGuestSpan(frame, symbol, address, bytes, exec::GuestMemoryAccess::Read);
    }

    if (symbol == "glDrawPixels" || symbol == "glReadPixels") {
        const size_t base = symbol == "glDrawPixels" ? 0 : 2;
        uint64_t widthRaw = 0, heightRaw = 0, formatRaw = 0, typeRaw = 0, address = 0;
        auto status = gpr(base + 0, widthRaw);
        if (!status)
            return status;
        status = gpr(base + 1, heightRaw);
        if (!status)
            return status;
        status = gpr(base + 2, formatRaw);
        if (!status)
            return status;
        status = gpr(base + 3, typeRaw);
        if (!status)
            return status;
        status = gpr(base + 4, address);
        if (!status)
            return status;
        const size_t alignment =
            symbol == "glReadPixels" ? policy.packAlignment : policy.unpackAlignment;
        const auto bytes = pixelStorageBytes(
            static_cast<int32_t>(widthRaw), static_cast<int32_t>(heightRaw),
            static_cast<uint32_t>(formatRaw), static_cast<uint32_t>(typeRaw), alignment);
        if (!bytes)
            return unsupportedLegacyPointer(symbol, "pixel format/type is not bounded");
        return validateGuestSpan(frame, symbol, address, *bytes,
                                 symbol == "glReadPixels" ? exec::GuestMemoryAccess::Write
                                                          : exec::GuestMemoryAccess::Read);
    }

    if (symbol == "glTexImage2D" || symbol == "glTexSubImage2D") {
        const size_t widthIndex = symbol == "glTexImage2D" ? 3 : 4;
        const size_t heightIndex = widthIndex + 1;
        const size_t formatIndex = symbol == "glTexImage2D" ? 6 : 6;
        const size_t typeIndex = 7;
        uint64_t widthRaw = 0, heightRaw = 0, formatRaw = 0, typeRaw = 0, address = 0;
        auto status = gpr(widthIndex, widthRaw);
        if (!status)
            return status;
        status = gpr(heightIndex, heightRaw);
        if (!status)
            return status;
        status = gpr(formatIndex, formatRaw);
        if (!status)
            return status;
        status = gpr(typeIndex, typeRaw);
        if (!status)
            return status;
        status = gpr(8, address);
        if (!status)
            return status;
        const auto bytes =
            pixelStorageBytes(static_cast<int32_t>(widthRaw), static_cast<int32_t>(heightRaw),
                              static_cast<uint32_t>(formatRaw), static_cast<uint32_t>(typeRaw),
                              policy.unpackAlignment);
        if (!bytes)
            return unsupportedLegacyPointer(symbol, "texture format/type is not bounded");
        return validateGuestSpan(frame, symbol, address, *bytes, exec::GuestMemoryAccess::Read,
                                 symbol == "glTexImage2D");
    }

    if (symbol == "glVertexPointer" || symbol == "glTexCoordPointer") {
        uint64_t sizeRaw = 0, typeRaw = 0, strideRaw = 0, address = 0;
        auto status = gpr(0, sizeRaw);
        if (!status)
            return status;
        status = gpr(1, typeRaw);
        if (!status)
            return status;
        status = gpr(2, strideRaw);
        if (!status)
            return status;
        status = gpr(3, address);
        if (!status)
            return status;
        return configureClientArray(
            frame, symbol, symbol == "glVertexPointer" ? policy.vertexArray : policy.texCoordArray,
            static_cast<int32_t>(sizeRaw), static_cast<uint32_t>(typeRaw),
            static_cast<int32_t>(strideRaw), address, symbol == "glVertexPointer" ? 2 : 1);
    }

    return unsupportedLegacyPointer(symbol, "no bounded pointer contract");
}

} // namespace mosaic::runtime::detail

#endif
