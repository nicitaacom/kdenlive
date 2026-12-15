/*
    SPDX-FileCopyrightText: 2017 Nicolas Carion
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "effectsrepository.hpp"
#include "assets/assetlist/view/assetlistwidget.hpp"
#include "core.h"
#include "kdenlivesettings.h"
#include "xml/xml.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTextStream>

#include <KLocalizedString>
#include <KMessageBox>

#include <mlt++/Mlt.h>

#include <algorithm>
#include <limits>

std::unique_ptr<EffectsRepository> EffectsRepository::instance;
std::once_flag EffectsRepository::m_onceFlag;

EffectsRepository::EffectsRepository()
    : AbstractAssetsRepository<AssetListType::AssetType>()
{
    init();
    initRegionBlurEffects();
    // Check that our favorite effects are valid
    QStringList invalidEffect;
    const QStringList effects = KdenliveSettings::favorite_effects();
    for (const QString &effect : effects) {
        if (!exists(effect)) {
            invalidEffect << effect;
        }
    }
    if (!invalidEffect.isEmpty()) {
        pCore->displayMessage(i18n("Some of your favorite effects are invalid and were removed: %1", invalidEffect.join(QLatin1Char(','))), ErrorMessage);
        QStringList newFavorites = KdenliveSettings::favorite_effects();
        for (const QString &effect : std::as_const(invalidEffect)) {
            newFavorites.removeAll(effect);
        }
        KdenliveSettings::setFavorite_effects(newFavorites);
    }
}

void EffectsRepository::initRegionBlurEffects()
{
    const QString regionService = QStringLiteral("kdenlive_region_blur");
    if (!hasInternalEffect(regionService)) {
        return;
    }
    const QSet<QString> blurServices{
        QStringLiteral("box_blur"), QStringLiteral("boxblur"), QStringLiteral("frei0r.squareblur"), QStringLiteral("frei0r.IIRblur"),
        QStringLiteral("avfilter.avgblur"), QStringLiteral("avfilter.gblur"), QStringLiteral("avfilter.smartblur"),
        QStringLiteral("avfilter.boxblur"), QStringLiteral("avfilter.sab"), QStringLiteral("avfilter.dblur"),
        QStringLiteral("kdenlive_spatial_blur"), QStringLiteral("kdenlive_motion_vector_blur"), QStringLiteral("kdenlive_blur_motion")};
    std::unordered_map<QString, Info> regionEffects;
    for (const auto &asset : m_assets) {
        if ((!blurServices.contains(asset.second.mltId) && asset.first != QLatin1String("motion_transform_blur")) ||
            asset.second.xml.tagName() != QLatin1String("effect")) {
            continue;
        }
        Info region = asset.second;
        region.id += QStringLiteral("-region");
        region.mltId = regionService;
        region.type = AssetListType::AssetType::Hidden;
        region.features.insert(QStringLiteral("tenbit"), false);
        // Clone the document so the existing full-frame effect definition remains intact.
        QDomDocument document;
        region.xml = document.importNode(asset.second.xml, true).toElement();
        document.appendChild(region.xml);
        region.xml.setAttribute(QStringLiteral("id"), region.id);
        region.xml.setAttribute(QStringLiteral("tag"), regionService);
        region.xml.setAttribute(QStringLiteral("type"), QStringLiteral("hidden"));
        auto parameter = [&](const QString &type, const QString &name, const QString &value, const QString &label) {
            QDomElement element = document.createElement(QStringLiteral("parameter"));
            element.setAttribute(QStringLiteral("type"), type);
            element.setAttribute(QStringLiteral("name"), name);
            element.setAttribute(QStringLiteral("default"), value);
            if (!label.isEmpty()) {
                QDomElement title = document.createElement(QStringLiteral("name"));
                title.appendChild(document.createTextNode(label));
                element.appendChild(title);
            }
            return element;
        };
        QDomElement area = parameter(QStringLiteral("animatedrect"), QStringLiteral("region_rect"),
                                     QStringLiteral("37.5% 37.5% 25% 25%"), i18n("Blur area"));
        area.setAttribute(QStringLiteral("opacity"), QStringLiteral("false"));
        region.xml.insertBefore(area, region.xml.firstChildElement(QStringLiteral("parameter")));
        region.xml.appendChild(parameter(QStringLiteral("bool"), QStringLiteral("region_full_frame"), QStringLiteral("0"), i18n("Blur entire image")));
        QDomElement source = parameter(QStringLiteral("fixed"), QStringLiteral("region_filter"), asset.second.mltId, QString());
        source.setAttribute(QStringLiteral("value"), asset.second.mltId);
        region.xml.appendChild(source);
        const QSet<QString> radiusNames{QStringLiteral("hradius"), QStringLiteral("vradius"), QStringLiteral("hori"), QStringLiteral("vert")};
        const QDomNodeList parameters = region.xml.elementsByTagName(QStringLiteral("parameter"));
        for (int i = 0; i < parameters.count(); ++i) {
            QDomElement element = parameters.at(i).toElement();
            if (radiusNames.contains(element.attribute(QStringLiteral("name"))) && element.attribute(QStringLiteral("default")) == QLatin1String("1")) {
                element.setAttribute(QStringLiteral("default"), QStringLiteral("20"));
            }
        }
        regionEffects.emplace(region.id, std::move(region));
    }
    m_assets.insert(regionEffects.begin(), regionEffects.end());
}

QString EffectsRepository::regionBlurId(const QString &assetId) const
{
    const QString regionId = assetId + QStringLiteral("-region");
    return exists(regionId) && m_assets.at(regionId).mltId == QLatin1String("kdenlive_region_blur") ? regionId : assetId;
}

Mlt::Properties *EffectsRepository::retrieveListFromMlt() const
{
    return pCore->getMltRepository()->filters();
}

Mlt::Properties *EffectsRepository::getMetadata(const QString &effectId) const
{
    return pCore->getMltRepository()->metadata(mlt_service_filter_type, effectId.toLatin1().data());
}

void EffectsRepository::parseCustomAssetFile(const QString &file_name, std::unordered_map<QString, Info> &customAssets) const
{
    QDomDocument doc;
    if (!Xml::docContentFromFile(doc, file_name, false)) {
        return;
    }

    QDomElement base = doc.documentElement();
    if (base.tagName() == QLatin1String("pendingeffects")) {
        const QDomNodeList pendingEffects = base.elementsByTagName(QStringLiteral("pendingeffect"));
        for (int i = 0; i < pendingEffects.count(); ++i) {
            const QDomElement effect = pendingEffects.item(i).toElement();
            Info result;
            result.id = effect.attribute(QStringLiteral("id"));
            result.name = Xml::getSubTagContent(effect, QStringLiteral("name"));
            result.description = Xml::getSubTagContent(effect, QStringLiteral("description"));
            result.xml = effect;
            result.type = AssetListType::AssetType::Pending;
            setDefaultFeatures(result);
            if (!result.id.isEmpty() && !result.name.isEmpty()) {
                customAssets[result.id] = result;
            }
        }
        return;
    }
    auto addGroup = [&](const QDomElement &group) {
        QDomNodeList effects = group.elementsByTagName(QStringLiteral("effect"));
        if (effects.count() > 1 || (effects.count() == 1 && group.attribute(QStringLiteral("nativePresetVersion")) == QLatin1String("1"))) {
            // Effect group
            Info result;
            result.xml = group;
            result.description = Xml::getSubTagContent(group, QStringLiteral("description"));
            // Get group type
            QString type = group.attribute(QStringLiteral("type"), QString());
            if (file_name.contains(QStringLiteral("effect-templates"))) {
                const QString localFolder = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
                bool isLocalFile = false;
                if (!localFolder.isEmpty()) {
                    QDir localDir(localFolder);
                    if (!localDir.relativeFilePath(file_name).startsWith(QLatin1String(".."))) {
                        // The file is inside our local storage folder
                        isLocalFile = true;
                    }
                }
                if (type == QLatin1String("customAudio")) {
                    result.type = isLocalFile ? AssetListType::AssetType::TemplateCustomAudio : AssetListType::AssetType::TemplateAudio;
                } else {
                    result.type = isLocalFile ? AssetListType::AssetType::TemplateCustom : AssetListType::AssetType::Template;
                }
            } else {
                if (type == QLatin1String("customAudio")) {
                    result.type = AssetListType::AssetType::CustomAudio;
                } else {
                    result.type = AssetListType::AssetType::Custom;
                }
            }
            setDefaultFeatures(result);
            // TODO: handle effect group features

            for (int i = 0; i < effects.count(); ++i) {
                QDomNode currentNode = effects.item(i);
                if (currentNode.isNull()) {
                    continue;
                }
                QDomElement currentEffect = currentNode.toElement();
                QString currentId = currentEffect.attribute(QStringLiteral("id"), QString());
                if (currentId.isEmpty()) {
                    currentId = currentEffect.attribute(QStringLiteral("tag"), QString());
                }
                if (!exists(currentId) && customAssets.count(currentId) == 0) {
                    qWarning() << "unsupported effect in group" << currentId << ":" << file_name;
                    return;
                }
            }
            result.id = group.attribute(QStringLiteral("id"), QString());
            if (result.id.isEmpty()) {
                result.id = QFileInfo(file_name).baseName();
            }
            if (!result.id.isEmpty()) {
                result.name = Xml::getSubTagContent(group, QStringLiteral("name"));
                if (result.name.isEmpty()) {
                    result.name = result.id;
                }
                if (m_includedList.contains(result.mltId)) {
                    result.included = true;
                }
                QDomNode features = group.firstChildElement(QLatin1String("features"));
                if (!features.isNull()) {
                    QDomNodeList featuresList = features.childNodes();
                    for (int i = 0; i < featuresList.count(); i++) {
                        const QDomElement &e = featuresList.at(i).toElement();
                        result.features.insert(e.attribute(QLatin1String("name")), e.attribute(QLatin1String("supported")) == QLatin1String("true"));
                    }
                }
                customAssets[result.id] = result;
            }
        }
    };
    if (base.tagName() == QLatin1String("effectgroup")) {
        addGroup(base);
        return;
    }
    if (base.tagName() == QLatin1String("effecttemplates")) {
        QDomNodeList groups = base.elementsByTagName(QStringLiteral("effectgroup"));
        for (int i = 0; i < groups.count(); ++i) {
            addGroup(groups.item(i).toElement());
        }
        return;
    }
    QDomNodeList effects = doc.elementsByTagName(QStringLiteral("effect"));
    int nbr_effect = effects.count();
    if (nbr_effect == 0) {
        qWarning() << "broken effect:" << file_name;
        return;
    }

    for (int i = 0; i < nbr_effect; ++i) {
        QDomNode currentNode = effects.item(i);
        if (currentNode.isNull()) {
            continue;
        }

        QDomElement currentEffect = currentNode.toElement();
        // First get asset type, Video effect by default
        AssetListType::AssetType assetType = AssetListType::AssetType::Video;
        const QString type = currentEffect.attribute(QStringLiteral("type"), QString());
        if (type == QLatin1String("audio")) {
            assetType = AssetListType::AssetType::Audio;
        } else if (type == QLatin1String("customVideo")) {
            assetType = AssetListType::AssetType::Custom;
        } else if (type == QLatin1String("customAudio")) {
            assetType = AssetListType::AssetType::CustomAudio;
        } else if (type == QLatin1String("hidden")) {
            assetType = AssetListType::AssetType::Hidden;
        } else if (type == QLatin1String("custom")) {
            // Old type effect, update to customVideo / customAudio
            const QString effectTag = currentEffect.attribute(QStringLiteral("tag"));
            std::unique_ptr<Mlt::Properties> metadata(getMetadata(effectTag));
            if (metadata && metadata->is_valid()) {
                Mlt::Properties tags(mlt_properties(metadata->get_data("tags")));
                if (QString(tags.get(0)) == QLatin1String("Audio")) {
                    assetType = AssetListType::AssetType::CustomAudio;
                    currentEffect.setAttribute(QStringLiteral("type"), QStringLiteral("customAudio"));
                } else {
                    assetType = AssetListType::AssetType::Custom;
                    currentEffect.setAttribute(QStringLiteral("type"), QStringLiteral("customVideo"));
                }
                Xml::docContentToFile(doc, file_name);
            }
        } else if (type == QLatin1String("text")) {
            assetType = AssetListType::AssetType::Text;
        }
        Info result;
        bool ok = parseInfoFromXml(currentEffect, result);
        if (!ok) {
            continue;
        }
        if (result.type != AssetListType::AssetType::Hidden) {
            result.type = assetType;
        }

        if (customAssets.count(result.id) > 0) {
            if (result.version < customAssets.at(result.id).version) {
                continue;
            }
        }
        customAssets[result.id] = result;
    }
}

std::unique_ptr<EffectsRepository> &EffectsRepository::get()
{
    std::call_once(m_onceFlag, [] { instance.reset(new EffectsRepository()); });
    return instance;
}

QStringList EffectsRepository::assetDirs() const
{
    QStringList dirs = QStandardPaths::locateAll(QStandardPaths::AppDataLocation, QStringLiteral("effect-templates"), QStandardPaths::LocateDirectory);
#ifdef Q_OS_WIN
    // On Windows, KNS downloads effects in AppData/local
    dirs << QStandardPaths::locateAll(QStandardPaths::AppLocalDataLocation, QStringLiteral("effect-templates"), QStandardPaths::LocateDirectory);
#endif
    dirs.append(QStandardPaths::locateAll(QStandardPaths::AppDataLocation, QStringLiteral("effects"), QStandardPaths::LocateDirectory));

    dirs << qtDataDir(QStringLiteral("effect-templates"));
    dirs << qtDataDir(QStringLiteral("effects"));

    return dirs;
}

void EffectsRepository::parseType(Mlt::Properties *metadata, Info &res)
{
    res.type = AssetListType::AssetType::Video;
    Mlt::Properties tags(mlt_properties(metadata->get_data("tags")));
    if (QString(tags.get(0)) == QLatin1String("Audio")) {
        res.type = AssetListType::AssetType::Audio;
    }
}

QStringList EffectsRepository::assetIncludedPath() const
{
    QStringList results = {QStringLiteral(":data/included_effects.txt")};
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/effects/"));
    if (dir.exists() && dir.exists(QStringLiteral("included_effects.txt"))) {
        results << dir.absoluteFilePath(QStringLiteral("included_effects.txt"));
    }
    return results;
}

QStringList EffectsRepository::assetExcludedPath() const
{
    return {QStringLiteral(":data/excluded_effects.txt")};
}

QStringList EffectsRepository::assetHiddenPath() const
{
    return {QStringLiteral(":data/hidden_effects.txt")};
}

QString EffectsRepository::assetPreferredListPath() const
{
    return QStringLiteral(":data/preferred_effects.txt");
}
std::unique_ptr<Mlt::Filter> EffectsRepository::getEffect(const QString &effectId) const
{
    Q_ASSERT(exists(effectId));
    QString service_name = m_assets.at(effectId).mltId;
    // We create the Mlt element from its name
    auto filter = std::make_unique<Mlt::Filter>(pCore->getProjectProfile(), service_name.toLatin1().constData(), nullptr);
    return filter;
}

bool EffectsRepository::hasInternalEffect(const QString &effectId) const
{
    // Retrieve the list of MLT's available assets.
    QScopedPointer<Mlt::Properties> assets(retrieveListFromMlt());
    int max = assets->count();
    for (int i = 0; i < max; ++i) {
        if (assets->get_name(i) == effectId) {
            return true;
        }
    }
    return false;
}

QString EffectsRepository::getCustomPath(const QString &id)
{
    QString customAssetDir = QStandardPaths::locate(QStandardPaths::AppDataLocation, QStringLiteral("effects"), QStandardPaths::LocateDirectory);
    QPair<QStringList, QStringList> results;
    QDir current_dir(customAssetDir);
    return current_dir.absoluteFilePath(QStringLiteral("%1.xml").arg(id));
}

QPair<QString, QString> EffectsRepository::reloadCustom(const QString &path)
{
    std::unordered_map<QString, Info> customAssets;
    parseCustomAssetFile(path, customAssets);
    QPair<QString, QString> result;
    // TODO: handle files with several effects
    for (const auto &custom : customAssets) {
        // Custom assets should override default ones
        m_assets[custom.first] = custom.second;
        result.first = custom.first;
        result.second = custom.second.mltId;
    }
    return result;
}

QVector<EffectsRepository::CutTransition> EffectsRepository::cutTransitions() const
{
    const auto assets = getNames();
    QMap<QString, QString> incoming;
    QMultiMap<QString, QString> incomingByNumber;
    static const QRegularExpression numberPattern(QStringLiteral("^\\s*(\\d+)\\.(\\d+)\\b"));
    for (const auto &asset : assets) {
        const auto &xml = m_assets.at(asset.first).xml;
        if (xml.attribute(QStringLiteral("nativePresetVersion")) == QLatin1String("1") &&
            xml.attribute(QStringLiteral("transitionRole")) == QLatin1String("in")) {
            const QString name = xml.firstChildElement(QStringLiteral("name")).text();
            incoming.insert(name, asset.first);
            const auto number = numberPattern.match(name);
            if (number.hasMatch()) {
                incomingByNumber.insert(number.captured(1) + QLatin1Char('.') + number.captured(2), asset.first);
            }
        }
    }
    QVector<CutTransition> transitions;
    for (const auto &asset : assets) {
        const auto &xml = m_assets.at(asset.first).xml;
        if (xml.attribute(QStringLiteral("nativePresetVersion")) != QLatin1String("1") ||
            xml.attribute(QStringLiteral("transitionRole")) != QLatin1String("out")) {
            continue;
        }
        const QString rawName = xml.firstChildElement(QStringLiteral("name")).text();
        if (!rawName.contains(QLatin1String("(1)"))) {
            continue;
        }
        QString pairName = rawName;
        pairName.replace(QLatin1String("(1)"), QLatin1String("(2)"));
        QString incomingId = incoming.value(pairName);
        const auto number = numberPattern.match(rawName);
        if (incomingId.isEmpty() && number.hasMatch()) {
            // Several source pairs use different durations, spelling or A/B
            // suffixes. Only fall back to the catalog number if it is unique.
            const auto candidates = incomingByNumber.values(number.captured(1) + QLatin1Char('.') + number.captured(2));
            if (candidates.size() == 1) {
                incomingId = candidates.constFirst();
            }
        }
        if (incomingId.isEmpty()) {
            continue;
        }
        QString displayName = asset.second;
        displayName.replace(QLatin1String(" (1)"), QString());
        const int camera = xml.attribute(QStringLiteral("cameraPreset")).toInt();
        const int frames = xml.attribute(QStringLiteral("transitionFrames")).toInt() +
                           m_assets.at(incomingId).xml.attribute(QStringLiteral("transitionFrames")).toInt();
        transitions.push_back({asset.first, incomingId, displayName,
                               camera ? -1 : number.hasMatch() ? number.captured(1).toInt() : std::numeric_limits<int>::max(),
                               camera ? camera : number.hasMatch() ? number.captured(2).toInt() : std::numeric_limits<int>::max(), camera, frames});
    }
    std::sort(transitions.begin(), transitions.end(), [](const CutTransition &a, const CutTransition &b) {
        if (a.family != b.family) {
            return a.family < b.family;
        }
        if (a.number != b.number) {
            return a.number < b.number;
        }
        const int nameOrder = QString::localeAwareCompare(a.name, b.name);
        return nameOrder == 0 ? a.outgoingId < b.outgoingId : nameOrder < 0;
    });
    return transitions;
}

bool EffectsRepository::isGroup(const QString &assetId) const
{
    if (m_assets.count(assetId) > 0) {
        QDomElement xml = m_assets.at(assetId).xml;
        if (xml.tagName() == QLatin1String("effectgroup")) {
            return true;
        }
    }
    return false;
}

QPair<QStringList, QStringList> EffectsRepository::fixDeprecatedEffects()
{
    QString customAssetDir = QStandardPaths::locate(QStandardPaths::AppDataLocation, QStringLiteral("effects"), QStandardPaths::LocateDirectory);
    QPair<QStringList, QStringList> results;
    QDir current_dir(customAssetDir);
    QStringList filter;
    filter << QStringLiteral("*.xml");
    const QStringList fileList = current_dir.entryList(filter, QDir::Files);
    for (const auto &file : fileList) {
        QString path = current_dir.absoluteFilePath(file);
        QPair<QString, QString> fixResult = fixCustomAssetFile(path);
        if (!fixResult.first.isEmpty()) {
            results.first << fixResult.first;
        } else if (!fixResult.second.isEmpty()) {
            results.second << fixResult.second;
        }
    }
    return results;
}

QPair<QString, QString> EffectsRepository::fixCustomAssetFile(const QString &path)
{
    QPair<QString, QString> results;
    QDomDocument doc;
    if (!Xml::docContentFromFile(doc, path, false)) {
        return results;
    }

    QDomElement base = doc.documentElement();
    if (base.tagName() == QLatin1String("effectgroup")) {
        // Groups not implemented
        return results;
    }
    QDomNodeList effects = doc.elementsByTagName(QStringLiteral("effect"));

    int nbr_effect = effects.count();
    if (nbr_effect == 0) {
        qWarning() << "broken effect:" << path;
        results.second = path;
        return results;
    }
    bool effectAdjusted = false;
    for (int i = 0; i < nbr_effect; ++i) {
        QDomNode currentNode = effects.item(i);
        if (currentNode.isNull()) {
            continue;
        }
        QDomElement currentEffect = currentNode.toElement();
        Info result;
        bool ok = parseInfoFromXml(currentEffect, result);
        if (!ok) {
            continue;
        }
        if (currentEffect.hasAttribute(QLatin1String("kdenlive_info"))) {
            // This is a pre 19.x custom effect, adjust param values
            // First backup effect in legacy folder
            QDir dir(QFileInfo(path).absoluteDir());
            if (!dir.mkpath(QStringLiteral("legacy"))) {
                // Cannot create the legacy folder, abort
                qWarning() << "Could not create old effects backup folder" << dir.absolutePath();
                results.second = path;
                return results;
            }
            currentEffect.removeAttribute(QLatin1String("kdenlive_info"));
            effectAdjusted = true;
            QDomNodeList params = currentEffect.elementsByTagName(QLatin1String("parameter"));
            for (int j = 0; j < params.count(); ++j) {
                QDomNode node = params.item(j);
                if (node.isNull()) {
                    continue;
                }
                QDomElement param = node.toElement();
                if (param.hasAttribute(QLatin1String("factor")) && (param.attribute(QLatin1String("type")) == QLatin1String("simplekeyframe") ||
                                                                    param.attribute(QLatin1String("type")) == QLatin1String("animated"))) {
                    // This is an old style effect, adjust current and default values
                    QString currentValue;
                    if (!param.hasAttribute(QLatin1String("value"))) {
                        currentValue = param.attribute(QLatin1String("keyframes"));
                    } else {
                        currentValue = param.attribute(QLatin1String("value"));
                    }
                    ok = false;
                    int factor = param.attribute(QLatin1String("factor")).toInt(&ok);
                    if (ok) {
                        double defaultVal = param.attribute(QLatin1String("default")).toDouble() / factor;
                        param.setAttribute(QLatin1String("default"), QString::number(defaultVal));
                        if (currentValue.contains(QLatin1Char('='))) {
                            QStringList valueStr = currentValue.split(QLatin1Char(';'));
                            QStringList resultStr;
                            for (const QString &val : std::as_const(valueStr)) {
                                if (val.contains(QLatin1Char('='))) {
                                    QString frame = val.section(QLatin1Char('='), 0, 0);
                                    QString frameVal = val.section(QLatin1Char('='), 1);
                                    double v = frameVal.toDouble() / factor;
                                    resultStr << QStringLiteral("%1=%2").arg(frame).arg(v);
                                } else {
                                    double v = val.toDouble() / factor;
                                    resultStr << QString::number(v);
                                }
                            }
                            param.setAttribute(QLatin1String("value"), resultStr.join(QLatin1Char(';')));
                        }
                    }
                }
            }
        }
    }
    if (effectAdjusted) {
        QDir dir(QFileInfo(path).absoluteDir());
        dir.cd(QStringLiteral("legacy"));
        QFile file(path);
        if (!file.copy(dir.absoluteFilePath(QFileInfo(file).fileName()))) {
            // Cannot copy the backup file
            qWarning() << "Could not copy old effect to" << dir.absoluteFilePath(QFileInfo(file).fileName());
            results.second = path;
            return results;
        }
        if (file.open(QFile::WriteOnly | QFile::Truncate)) {
            QTextStream out(&file);
            out << doc.toString();
        } else {
            KMessageBox::error(QApplication::activeWindow(), i18n("Cannot write to file %1", file.fileName()));
        }
        file.close();
        results.first = path;
    }
    return results;
}

void EffectsRepository::deleteEffect(const QString &id)
{
    if (!exists(id)) {
        return;
    }
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/effects/"));
    QFile file(dir.absoluteFilePath(id + QStringLiteral(".xml")));
    if (file.exists()) {
        file.remove();
        m_assets.erase(id);
    }
}

bool EffectsRepository::isAudioEffect(const QString &assetId) const
{
    if (m_assets.count(assetId) > 0) {
        AssetListType::AssetType type = m_assets.at(assetId).type;
        return AssetListWidget::isAudioType(type);
    }
    return false;
}

bool EffectsRepository::isTextEffect(const QString &assetId) const
{
    if (m_assets.count(assetId) > 0) {
        if (m_assets.at(assetId).type == AssetListType::AssetType::Text) {
            return true;
        }
    }
    return false;
}

const QStringList EffectsRepository::getAssetListByMltTag(const QString &mltTag) const
{
    if (m_assets.count(mltTag) > 0) {
        return {mltTag};
    }
    QStringList matches;
    for (auto &a : m_assets) {
        if (a.second.mltId == mltTag) {
            matches << a.first;
        }
    }
    return matches;
}
