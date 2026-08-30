/*
 * Mosaic Qt QPA private-header compatibility redirect.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * QEventDispatcherCoreFoundation belongs to QtCorePrivate. Older prototype
 * code included it through a QtGui-private path; keep the common QPA source
 * version-neutral while resolving the class from its actual module.
 */
#pragma once
#include <QtCore/private/qeventdispatcher_cf_p.h>
