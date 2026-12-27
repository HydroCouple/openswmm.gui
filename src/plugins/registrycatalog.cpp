/**
 * @file registrycatalog.cpp
 * @brief Strict reader for the HydroCouple Registry index.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/registrycatalog.h"
#include "plugins/extensionmanager.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QSysInfo>
#include <QUrl>
#include <cmath>

namespace openswmmvis
{
namespace
{
QString tr(const char *text)
{
    return QCoreApplication::translate("RegistryCatalog", text);
}

/** @brief True for an absolute HTTPS address with a host and no embedded credentials. */
bool isHttps(const QString &address)
{
    const QUrl url(address, QUrl::StrictMode);
    return url.isValid() && url.scheme() == QLatin1String("https") && !url.host().isEmpty() &&
           url.userInfo().isEmpty();
}

/** @brief Read an array of strings; false if the value is present and is anything else. */
bool readStrings(const QJsonValue &value, QStringList &out)
{
    if (value.isUndefined())
        return true;
    if (!value.isArray())
        return false;
    for (const auto &item : value.toArray()) {
        if (!item.isString())
            return false;
        out.append(item.toString());
    }
    return true;
}

/** @brief Read one part; returns the reason it is malformed, or empty. */
QString readPart(const QJsonObject &object, const QSet<QString> &kinds, RegistryPart &part)
{
    part.kind = object.value(QLatin1String("kind")).toString();
    if (!kinds.contains(part.kind))
        return tr("a part has an unknown kind");
    static const QRegularExpression sha(QStringLiteral("^[0-9a-f]{64}$"));
    const auto artifacts = object.value(QLatin1String("artifacts"));
    if (!artifacts.isUndefined() && !artifacts.isArray())
        return tr("a part's files are not a list");
    for (const auto &value : artifacts.toArray()) {
        const auto file = value.toObject();
        RegistryArtifact artifact;
        artifact.platform = file.value(QLatin1String("platform")).toString();
        artifact.arch = file.value(QLatin1String("arch")).toString();
        artifact.url = file.value(QLatin1String("url")).toString();
        artifact.sha256 = file.value(QLatin1String("sha256")).toString();
        const double size = file.value(QLatin1String("size")).toDouble(-1);
        if (artifact.platform.isEmpty() || !isHttps(artifact.url) ||
            !sha.match(artifact.sha256).hasMatch() || size < 1 || size != std::floor(size))
            return tr("a file lacks a platform, a secure address, a SHA-256 or a size");
        artifact.size = static_cast<qint64>(size);
        const auto toolchain = file.value(QLatin1String("toolchain"));
        if (!toolchain.isUndefined() && !toolchain.isString())
            return tr("a file's toolchain is not text");
        artifact.toolchain = toolchain.toString();
        part.artifacts.append(artifact);
    }
    const auto install = object.value(QLatin1String("install")).toObject();
    part.skill = object.value(QLatin1String("skill")).toString();
    part.installMethod = install.value(QLatin1String("method")).toString();
    part.installRequirement = install.value(QLatin1String("requirement")).toString();
    const auto compatibility = object.value(QLatin1String("compatibility"));
    if (!compatibility.isUndefined() && !compatibility.isObject())
        return tr("a part's compatibility is not a set of named values");
    const auto keys = compatibility.toObject();
    for (auto it = keys.begin(); it != keys.end(); ++it) {
        if (it.value().isString())
            part.compatibility.insert(it.key(), it.value().toString());
        else if (it.value().isDouble() && it.value().toDouble() == std::floor(it.value().toDouble()))
            part.compatibility.insert(it.key(), QString::number(static_cast<qint64>(it.value().toDouble())));
        else
            return tr("a part's compatibility holds a value that is neither text nor a whole number");
    }
    return {};
}

/** @brief True if what this copy has satisfies what a part was built against. */
bool satisfies(const QString &key, const QString &has, const QString &needs)
{
    // The two rules of ExtensionManager::compatibilityError(): an extension may use an older SDK
    // of the same major version, and Qt's patch level does not matter.
    if (key == QLatin1String("swmmvisSdkApi"))
        return has.section(QLatin1Char('.'), 0, 0) == needs.section(QLatin1Char('.'), 0, 0) &&
               needs.section(QLatin1Char('.'), 1, 1).toInt() <= has.section(QLatin1Char('.'), 1, 1).toInt();
    if (key == QLatin1String("qt"))
        return has.section(QLatin1Char('.'), 0, 1) == needs.section(QLatin1Char('.'), 0, 1);
    return has == needs;
}

/** @brief The name a person knows an operating system token by. */
QString systemName(const QString &platform)
{
    if (platform == QLatin1String("macos"))
        return QStringLiteral("macOS");
    if (platform == QLatin1String("windows"))
        return QStringLiteral("Windows");
    if (platform == QLatin1String("linux"))
        return QStringLiteral("Linux");
    return platform;
}
}

namespace
{
/// The compatibility key of the engine SWMMVis runs, as setEngineCompatibilityKey() got it.
QString &engineCompatibilityKey()
{
    static QString key;
    return key;
}
}

void RegistryHost::setEngineCompatibilityKey(const QString &key)
{
    engineCompatibilityKey() = key;
}

RegistryHost RegistryHost::current()
{
    RegistryHost host;
    const auto sdk = ExtensionManager::buildManifest();
    host.compatibility.insert(QStringLiteral("swmmvisSdkApi"), sdk.sdkApiVersion);
    host.compatibility.insert(QStringLiteral("qt"), sdk.qtVersion);
    host.sdkToolchain = sdk.compilerAbi.toLower();
    // The key is its API piece, a colon, and its toolchain piece, which holds no colon.
    const auto &key = engineCompatibilityKey();
    const auto split = key.lastIndexOf(QLatin1Char(':'));
    if (key.startsWith(QLatin1String("openswmm-engine-compat/")) && split > key.indexOf(QLatin1Char(':')) &&
        split + 1 < key.size()) {
        host.compatibility.insert(QStringLiteral("engineApi"), key.left(split));
        host.toolchain = key.mid(split + 1);
    }
#if defined(Q_OS_MACOS)
    host.platform = QStringLiteral("macos");
#elif defined(Q_OS_WIN)
    host.platform = QStringLiteral("windows");
#else
    host.platform = QStringLiteral("linux");
#endif
    host.arch = QSysInfo::currentCpuArchitecture();
    return host;
}

RegistryFit RegistryFit::of(const RegistryComponent &component, const RegistryHost &host)
{
    using Verdict = RegistryFit::Verdict;
    // Later entries are worse; the listing takes the worst verdict of its parts.
    static const QList<Verdict> order{Verdict::NothingToInstall, Verdict::Fits, Verdict::Unchecked,
                                      Verdict::OtherBuild, Verdict::OtherProcessor,
                                      Verdict::OtherSystem};
    Verdict worst = Verdict::NothingToInstall;
    for (const auto &part : component.parts) {
        Verdict verdict = Verdict::NothingToInstall;
        if (!part.artifacts.isEmpty()) {
            bool system = false;
            bool processor = false;
            const auto &hostToolchain = host.toolchainFor(part.kind);
            bool toolchain = false; // A file that names this copy's toolchain, or none.
            bool unknown = false;   // A file whose toolchain cannot be compared here.
            for (const auto &file : part.artifacts) {
                if (file.platform != host.platform && file.platform != QLatin1String("any"))
                    continue;
                system = true;
                if (!file.arch.isEmpty() && file.arch != host.arch)
                    continue;
                processor = true;
                if (file.toolchain.isEmpty() || file.toolchain == hostToolchain)
                    toolchain = true;
                else if (hostToolchain.isEmpty())
                    unknown = true;
            }
            verdict = !system ? Verdict::OtherSystem
                      : !processor ? Verdict::OtherProcessor
                      : toolchain ? Verdict::Fits
                      : unknown ? Verdict::Unchecked : Verdict::OtherBuild;
        } else if (!part.installMethod.isEmpty()) {
            verdict = Verdict::Fits;
        }
        if (verdict == Verdict::Fits || verdict == Verdict::Unchecked) {
            for (auto it = part.compatibility.begin(); it != part.compatibility.end(); ++it) {
                const auto known = host.compatibility.constFind(it.key());
                if (known == host.compatibility.constEnd())
                    verdict = Verdict::Unchecked;
                else if (!satisfies(it.key(), *known, it.value())) {
                    verdict = Verdict::OtherBuild;
                    break;
                }
            }
        }
        if (order.indexOf(verdict) > order.indexOf(worst))
            worst = verdict;
    }
    RegistryFit fit;
    fit.verdict = worst;
    switch (worst) {
    case Verdict::NothingToInstall:
        fit.text = tr("Nothing to install");
        break;
    case Verdict::Fits:
        fit.text = tr("Fits this computer");
        break;
    case Verdict::Unchecked:
        fit.text = tr("Has a file for this computer; checked further at installation");
        break;
    case Verdict::OtherSystem:
        fit.text = tr("No file for %1").arg(systemName(host.platform));
        break;
    case Verdict::OtherProcessor:
        fit.text = tr("No file for this processor (%1)").arg(host.arch);
        break;
    case Verdict::OtherBuild:
        fit.text = tr("Built for another version of the engine or of SWMMVis");
        break;
    }
    return fit;
}

QStringList RegistryComponent::kinds() const
{
    QStringList out;
    for (const auto &part : parts)
        if (!out.contains(part.kind))
            out.append(part.kind);
    return out;
}

QStringList RegistryCatalog::tiers()
{
    return {QStringLiteral("built-in"), QStringLiteral("bundled"), QStringLiteral("official"),
            QStringLiteral("verified"), QStringLiteral("community")};
}

std::optional<RegistryCatalog> RegistryCatalog::parse(const QByteArray &json, QString *error)
{
    QString unused;
    QString &reason = error ? *error : unused;
    reason.clear();
    QJsonParseError parseError{};
    const auto document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        reason = tr("The file is not JSON.");
        return std::nullopt;
    }
    const auto root = document.object();
    if (root.value(QLatin1String("schema")).toString() != schema()) {
        reason = tr("The file is not a registry index this version can read.");
        return std::nullopt;
    }
    const double sequence = root.value(QLatin1String("sequence")).toDouble(-1);
    if (sequence < 0 || sequence != std::floor(sequence) ||
        !root.value(QLatin1String("components")).isArray()) {
        reason = tr("The index has no sequence number or no list of components.");
        return std::nullopt;
    }

    RegistryCatalog catalog;
    catalog.mSequence = static_cast<qint64>(sequence);
    catalog.mGenerated = root.value(QLatin1String("generated")).toString();

    const auto categories = root.value(QLatin1String("categories")).toObject();
    for (const auto &list : {QStringLiteral("kinds"), QStringLiteral("functions"),
                             QStringLiteral("domains"), QStringLiteral("tiers")}) {
        const auto tokens = categories.value(list).toObject();
        for (auto it = tokens.begin(); it != tokens.end(); ++it) {
            const auto entry = it.value().toObject();
            catalog.mCategories[list].insert(
                it.key(), {entry.value(QLatin1String("label")).toString(),
                           entry.value(QLatin1String("description")).toString()});
            catalog.mCategoryOrder[list].append(it.key());
        }
    }
    const QSet<QString> kinds(catalog.mCategoryOrder.value(QStringLiteral("kinds")).cbegin(),
                              catalog.mCategoryOrder.value(QStringLiteral("kinds")).cend());
    if (kinds.isEmpty()) {
        reason = tr("The index does not say what kinds of part exist.");
        return std::nullopt;
    }

    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z][A-Za-z0-9_.-]*$"));
    QSet<QString> seen;
    for (const auto &value : root.value(QLatin1String("components")).toArray()) {
        const auto entry = value.toObject();
        const auto manifest = entry.value(QLatin1String("manifest")).toObject();
        RegistryComponent component;
        component.id = entry.value(QLatin1String("id")).toString();
        const auto refuse = [&](const QString &why) {
            reason = tr("Listing %1: %2.").arg(component.id.isEmpty() ? tr("(no id)") : component.id, why);
            return std::nullopt;
        };
        if (!idPattern.match(component.id).hasMatch() || !component.id.contains(QLatin1Char('.')))
            return refuse(tr("the identifier is not valid"));
        if (seen.contains(component.id))
            return refuse(tr("the identifier is listed twice"));
        seen.insert(component.id);
        if (manifest.value(QLatin1String("id")).toString() != component.id)
            return refuse(tr("the release manifest is for another identifier"));
        component.manifestJson = QJsonDocument(manifest).toJson(QJsonDocument::Indented);
        component.repository = entry.value(QLatin1String("repository")).toString();
        if (!isHttps(component.repository))
            return refuse(tr("the repository address is not a secure address"));
        component.tier = entry.value(QLatin1String("tier")).toString();
        if (component.tier.isEmpty())
            return refuse(tr("it has no tier"));
        // A tier added to the registry after this version: claim no check it cannot explain.
        if (!tiers().contains(component.tier))
            component.tier = QStringLiteral("community");
        component.function = entry.value(QLatin1String("function")).toString();
        if (!readStrings(entry.value(QLatin1String("maintainers")), component.maintainers) ||
            !readStrings(entry.value(QLatin1String("domains")), component.domains) ||
            !readStrings(entry.value(QLatin1String("keywords")), component.keywords))
            return refuse(tr("maintainers, domains or keywords are not lists of text"));
        component.caption = manifest.value(QLatin1String("caption")).toString();
        component.description = manifest.value(QLatin1String("description")).toString();
        component.version = manifest.value(QLatin1String("version")).toString();
        component.vendor = manifest.value(QLatin1String("vendor")).toString();
        component.license = manifest.value(QLatin1String("license")).toString();
        if (component.caption.isEmpty() || component.version.isEmpty() ||
            component.vendor.isEmpty() || component.license.isEmpty())
            return refuse(tr("the name, version, author or license is missing"));
        // Optional addresses are kept only when they are secure ones, so no view can be
        // handed any other kind of link.
        component.url = manifest.value(QLatin1String("url")).toString();
        if (!isHttps(component.url))
            component.url.clear();
        component.citation = manifest.value(QLatin1String("citation")).toString();
        if (!isHttps(component.citation))
            component.citation.clear();
        const auto parts = manifest.value(QLatin1String("parts")).toArray();
        if (parts.isEmpty())
            return refuse(tr("it has no parts"));
        for (const auto &partValue : parts) {
            RegistryPart part;
            if (const auto why = readPart(partValue.toObject(), kinds, part); !why.isEmpty())
                return refuse(why);
            component.parts.append(part);
        }
        catalog.mComponents.append(component);
    }

    // Versions the registry has revoked. An index from before it listed them has no such key.
    const auto revoked = root.value(QLatin1String("revoked"));
    bool readable = revoked.isUndefined() || revoked.isArray();
    for (const auto &value : revoked.toArray()) {
        const auto entry = value.toObject();
        const RegistryRevocation item{entry.value(QLatin1String("id")).toString(),
                                      entry.value(QLatin1String("version")).toString(),
                                      entry.value(QLatin1String("date")).toString(),
                                      entry.value(QLatin1String("reason")).toString()};
        readable = readable && idPattern.match(item.id).hasMatch() && !item.version.isEmpty() &&
                   !item.reason.isEmpty();
        catalog.mRevoked.append(item);
    }
    if (!readable) {
        // Not half of it: a list that cannot be read in full is not a list to act on.
        reason = tr("The index's list of revoked versions cannot be read.");
        return std::nullopt;
    }
    return catalog;
}

const RegistryRevocation *RegistryCatalog::revocation(const QString &id, const QString &version) const
{
    for (const auto &item : mRevoked)
        if (item.id == id && item.version == version)
            return &item;
    return nullptr;
}

const RegistryComponent *RegistryCatalog::find(const QString &id) const
{
    for (const auto &component : mComponents)
        if (component.id == id)
            return &component;
    return nullptr;
}

QString RegistryCatalog::label(const QString &list, const QString &token) const
{
    const auto text = mCategories.value(list).value(token).label;
    return text.isEmpty() ? token : text;
}

QString RegistryCatalog::description(const QString &list, const QString &token) const
{
    return mCategories.value(list).value(token).description;
}

QStringList RegistryCatalog::tokens(const QString &list) const
{
    return mCategoryOrder.value(list);
}
}
