/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "titleclipboard.h"
#include "core.h"
#include "doc/kdenlivedoc.h"
#include "projectclip.h"
#include "projectfolder.h"
#include "projectitemmodel.h"
#include "xml/xml.hpp"

namespace TitleClipboard {
bool isTitle(const std::shared_ptr<ProjectClip> &clip)
{
    return clip && (clip->clipType() == ClipType::Text || clip->clipType() == ClipType::TextTemplate);
}

void markCopy(QDomElement &producer)
{
    // Snapshot external titles at copy time. Editing the paste must not
    // write to the source file. Template titles have their own text property.
    if (producer.attribute(QStringLiteral("type")).toInt() == int(ClipType::Text) &&
        Xml::getXmlProperty(producer, QStringLiteral("xmldata")).isEmpty()) {
        const QString path = Xml::getXmlProperty(producer, QStringLiteral("resource"));
        QDomDocument doc;
        if (path.endsWith(QLatin1String(".kdenlivetitle"), Qt::CaseInsensitive) && Xml::docContentFromFile(doc, path, false) &&
            doc.documentElement().tagName() == QLatin1String("kdenlivetitle")) {
            Xml::setXmlProperty(producer, QStringLiteral("xmldata"), doc.toString());
        }
    }
    producer.setAttribute(QStringLiteral("independentTitle"), 1);
}

bool isCopy(const QDomElement &producer)
{
    return producer.attribute(QStringLiteral("independentTitle")) == QLatin1String("1") &&
           Xml::getXmlProperty(producer, QStringLiteral("mlt_service")) == QLatin1String("kdenlivetitle");
}

void resetIdentity(QDomElement &producer)
{
    Xml::removeXmlProperty(producer, QStringLiteral("kdenlive:uniqueId"));
    Xml::removeXmlProperty(producer, QStringLiteral("kdenlive:file_hash"));
    Xml::removeXmlProperty(producer, QStringLiteral("kdenlive:control_uuid"));
    if (!Xml::getXmlProperty(producer, QStringLiteral("xmldata")).isEmpty()) {
        Xml::removeXmlProperty(producer, QStringLiteral("resource"));
    }
}

bool pasteTitle(const std::shared_ptr<ProjectClip> &source, const QDomElement &snapshot, QString &id, Fun &undo, Fun &redo, const QString &folderId)
{
    // Keep source effects, but recover the text as it was at Ctrl+C even if
    // the original has subsequently been edited. Synchronous creation puts
    // both the bin item and its placement in the same undo command.
    if (!isTitle(source) || !source->statusReady() || !source->parent()) {
        return false;
    }
    auto producer = source->cloneProducer();
    if (!producer || !producer->is_valid()) {
        return false;
    }
    id = QString::number(pCore->projectItemModel()->getFreeClipId());
    producer->set("kdenlive:id", id.toInt());
    producer->Mlt::Properties::clear("kdenlive:control_uuid");
    producer->Mlt::Properties::clear("kdenlive:uniqueId");
    producer->Mlt::Properties::clear("kdenlive:file_hash");
    for (const char *key : {"xmldata", "templatetext", "kdenlive:clipname", "kdenlive:duration", "length"}) {
        const QString value = Xml::getXmlProperty(snapshot, QString::fromLatin1(key));
        if (!value.isEmpty() || (source->clipType() == ClipType::TextTemplate && QLatin1String(key) == QLatin1String("templatetext"))) {
            producer->set(key, value.toUtf8().constData());
        }
    }
    if (!Xml::getXmlProperty(snapshot, QStringLiteral("xmldata")).isEmpty()) {
        producer->set("resource", "");
        producer->set("force_reload", 1);
    }
    return pCore->projectItemModel()->requestAddBinClip(id, producer, folderId.isEmpty() ? source->parent()->clipId() : folderId, undo, redo);
}

QString binScene(const std::shared_ptr<ProjectClip> &clip)
{
    if (!isTitle(clip) || !clip->statusReady() || !pCore->currentDoc()) {
        return {};
    }
    QDomDocument xml;
    auto producer = clip->toXml(xml);
    if (producer.isNull()) {
        return {};
    }
    markCopy(producer);
    const int duration = qMax(1, clip->duration().frames(pCore->getCurrentFps()));
    QDomDocument doc;
    auto scene = doc.createElement(QStringLiteral("kdenlive-scene"));
    doc.appendChild(scene);
    scene.setAttribute(QStringLiteral("documentid"), pCore->currentDoc()->getDocumentProperty(QStringLiteral("documentid")));
    scene.setAttribute(QStringLiteral("fps"), QString::number(pCore->getCurrentFps()));
    scene.setAttribute(QStringLiteral("duration"), duration);
    scene.setAttribute(QStringLiteral("masterTrack"), 0);
    scene.setAttribute(QStringLiteral("videoTracks"), 1);
    auto item = doc.createElement(QStringLiteral("clip"));
    item.setAttribute(QStringLiteral("binid"), clip->binId());
    item.setAttribute(QStringLiteral("track"), 0);
    item.setAttribute(QStringLiteral("in"), 0);
    item.setAttribute(QStringLiteral("out"), duration - 1);
    item.setAttribute(QStringLiteral("state"), int(PlaylistState::VideoOnly));
    item.setAttribute(QStringLiteral("speed"), 1);
    item.setAttribute(QStringLiteral("audioStream"), -1);
    scene.appendChild(item);
    auto bin = doc.createElement(QStringLiteral("bin"));
    scene.appendChild(bin);
    bin.appendChild(doc.importNode(producer, true));
    return doc.toString();
}
} // namespace TitleClipboard
