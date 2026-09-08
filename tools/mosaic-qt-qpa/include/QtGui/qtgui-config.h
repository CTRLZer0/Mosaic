/*
 * Mosaic Qt QPA ABI feature override.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Qt's QPlatformIntegration vtable is feature-dependent. Build variants can
 * deliberately mirror the guest's QtGui feature surface without modifying the
 * installed Qt SDK.
 */
#pragma once

#include_next <QtGui/qtgui-config.h>

#ifdef MOSAIC_QPA_DISABLE_VULKAN
#  undef QT_FEATURE_vulkan
#  define QT_FEATURE_vulkan -1
#endif

#ifdef MOSAIC_QPA_DISABLE_DRAGANDDROP
#  undef QT_FEATURE_draganddrop
#  define QT_FEATURE_draganddrop -1
#endif

#ifdef MOSAIC_QPA_DISABLE_ACCESSIBILITY
#  undef QT_FEATURE_accessibility
#  define QT_FEATURE_accessibility -1
#endif

#ifdef MOSAIC_QPA_DISABLE_OPENGL
#  undef QT_FEATURE_opengl
#  define QT_FEATURE_opengl -1
#  ifndef QT_NO_OPENGL
#    define QT_NO_OPENGL
#  endif
#endif

#ifdef MOSAIC_QPA_DISABLE_CLIPBOARD
#  undef QT_FEATURE_clipboard
#  define QT_FEATURE_clipboard -1
#  ifndef QT_NO_CLIPBOARD
#    define QT_NO_CLIPBOARD
#  endif
#endif

#ifdef MOSAIC_QPA_DISABLE_SESSIONMANAGER
#  undef QT_FEATURE_sessionmanager
#  define QT_FEATURE_sessionmanager -1
#  ifndef QT_NO_SESSIONMANAGER
#    define QT_NO_SESSIONMANAGER
#  endif
#endif
