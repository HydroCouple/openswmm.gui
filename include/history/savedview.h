/**
 * @file      savedview.h
 * @brief     The map view a revision keeps (G16): what it holds of the project settings file.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A saved view is a part of the project settings file (.oswp) as ProjectSerializer writes it,
 * kept with a revision under the kind "view" (engine #409). It holds the map only (C3-41): the
 * canvas (extent, map CRS, layer order, 2D or 3D), the basemaps and GIS layers, and of the
 * window's session the model layer's styles, labels and visibility, the mesh, result and
 * particle trace layers, and the legend and time overlays (C3-45). Notes, annotations, analysis
 * runs and the rest of the session are not part of it. Restoring writes the view into the
 * settings file before the project is opened again, which applies it as any open does.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SAVEDVIEW_H
#define SAVEDVIEW_H

#include <QJsonObject>
#include <QString>

namespace openswmmvis::history
{

/// The kind a saved map view is attached under.
inline const QString kViewKind = QStringLiteral("view");

/// The view in project settings @p settings (a .oswp root), from its first session.
QJsonObject viewOf(const QJsonObject &settings);

/// @p settings with its view replaced by @p view: a part of the view that @p view lacks is
/// removed, and everything else is kept. A settings root without a session gains one.
QJsonObject withView(QJsonObject settings, const QJsonObject &view);

/// "6 layers with their styles and labels, and the map extent": a view of @p layers layers,
/// with @p labels when the model layer's labels are set, and @p extent when it has one.
QString viewSummary(int layers, bool labels, bool extent);

/// The summary of a saved view.
QString viewSummary(const QJsonObject &view);

} // namespace openswmmvis::history

#endif // SAVEDVIEW_H
