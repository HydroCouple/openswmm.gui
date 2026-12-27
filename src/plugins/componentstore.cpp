/**
 * @file componentstore.cpp
 * @brief Reads and writes the per-user folder of installed components and their receipts.
 */
#include "plugins/componentstore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>

namespace openswmmvis
{

namespace
{
const QString kRevokedFolder = QStringLiteral(".revoked");
const QString kRevokedNote = QStringLiteral("revoked.json");

QString text(const char *source)
{
    return QCoreApplication::translate("ComponentStore", source);
}

bool isSha256(const QString &value)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}$"));
    return pattern.match(value).hasMatch();
}

/// A relative path with '/' that stays inside its folder.
bool isInnerPath(const QString &path)
{
    if (path.isEmpty() || path.startsWith(QLatin1Char('/')) || path.contains(QLatin1Char('\\')) ||
        path.contains(QLatin1Char(':')))
        return false;
    for (const auto &segment : path.split(QLatin1Char('/')))
        if (segment.isEmpty() || segment == QLatin1String(".") || segment == QLatin1String(".."))
            return false;
    return true;
}
} // namespace

QByteArray ComponentReceipt::toJson() const
{
    QJsonArray from, held;
    for (const auto &artifact : artifacts)
        from.append(QJsonObject{{QStringLiteral("url"), artifact.url},
                                {QStringLiteral("sha256"), artifact.sha256},
                                {QStringLiteral("size"), artifact.size}});
    for (const auto &file : files)
        held.append(QJsonObject{{QStringLiteral("path"), file.path},
                                {QStringLiteral("sha256"), file.sha256},
                                {QStringLiteral("size"), file.size}});
    const QJsonObject receipt{{QStringLiteral("schema"), schema()},
                              {QStringLiteral("id"), id},
                              {QStringLiteral("version"), version},
                              {QStringLiteral("tier"), tier},
                              {QStringLiteral("repository"), repository},
                              {QStringLiteral("kinds"), QJsonArray::fromStringList(kinds)},
                              {QStringLiteral("indexSequence"), indexSequence},
                              {QStringLiteral("installedAt"), installedAt},
                              {QStringLiteral("installedBy"), installedBy},
                              {QStringLiteral("artifacts"), from},
                              {QStringLiteral("files"), held}};
    return QJsonDocument(receipt).toJson(QJsonDocument::Indented);
}

std::optional<ComponentReceipt> ComponentReceipt::fromJson(const QByteArray &json, QString *why)
{
    const auto refuse = [why](const QString &reason) -> std::optional<ComponentReceipt> {
        if (why)
            *why = reason;
        return std::nullopt;
    };
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return refuse(text("The receipt cannot be read."));
    const auto object = document.object();
    if (object.value(QStringLiteral("schema")).toString() != schema())
        return refuse(text("The receipt is of a kind this version does not read."));
    ComponentReceipt receipt;
    receipt.id = object.value(QStringLiteral("id")).toString();
    receipt.version = object.value(QStringLiteral("version")).toString();
    if (!ComponentStore::validNames(receipt.id, receipt.version))
        return refuse(text("The receipt names no usable identifier or version."));
    receipt.tier = object.value(QStringLiteral("tier")).toString();
    receipt.repository = object.value(QStringLiteral("repository")).toString();
    for (const auto &kind : object.value(QStringLiteral("kinds")).toArray())
        receipt.kinds.append(kind.toString());
    receipt.indexSequence = qint64(object.value(QStringLiteral("indexSequence")).toDouble());
    receipt.installedAt = object.value(QStringLiteral("installedAt")).toString();
    receipt.installedBy = object.value(QStringLiteral("installedBy")).toString();
    for (const auto &value : object.value(QStringLiteral("artifacts")).toArray()) {
        const auto artifact = value.toObject();
        receipt.artifacts.append({artifact.value(QStringLiteral("url")).toString(),
                                  artifact.value(QStringLiteral("sha256")).toString(),
                                  qint64(artifact.value(QStringLiteral("size")).toDouble())});
    }
    for (const auto &value : object.value(QStringLiteral("files")).toArray()) {
        const auto file = value.toObject();
        const ReceiptFile entry{file.value(QStringLiteral("path")).toString(),
                                file.value(QStringLiteral("sha256")).toString(),
                                qint64(file.value(QStringLiteral("size")).toDouble())};
        if (!isInnerPath(entry.path) || !isSha256(entry.sha256) || entry.size < 0)
            return refuse(text("The receipt lists a file it cannot vouch for."));
        receipt.files.append(entry);
    }
    return receipt;
}

ComponentStore::ComponentStore(const QString &home) : mHome(QDir::cleanPath(home)) {}

QString ComponentStore::defaultHome()
{
    const auto chosen = qEnvironmentVariable("HYDROCOUPLE_COMPONENTS_HOME");
    if (!chosen.isEmpty())
        return QDir::cleanPath(chosen);
    // GenericDataLocation is the per-user data folder the header names, on all three systems.
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
        .filePath(QStringLiteral("hydrocouple/components"));
}

ComponentStore *ComponentStore::instance()
{
    static ComponentStore store;
    return &store;
}

QString ComponentStore::incoming() const
{
    return QDir(mHome).filePath(QStringLiteral(".incoming"));
}

bool ComponentStore::validNames(const QString &id, const QString &version)
{
    // The registry's own patterns for an identifier and a version. Neither can begin with a
    // dot or hold a separator, so neither can name a folder outside the store.
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z][A-Za-z0-9_.-]{0,127}$"));
    static const QRegularExpression versionPattern(QStringLiteral("^[0-9][A-Za-z0-9.+-]{0,63}$"));
    return idPattern.match(id).hasMatch() && versionPattern.match(version).hasMatch() &&
           !id.contains(QLatin1String("..")) && !version.contains(QLatin1String("..")) &&
           !id.endsWith(QLatin1Char('.')) && !version.endsWith(QLatin1Char('.'));
}

QString ComponentStore::folderFor(const QString &id, const QString &version) const
{
    if (!validNames(id, version))
        return {};
    return QDir(mHome).filePath(id + QLatin1Char('/') + version);
}

QList<ComponentReceipt> ComponentStore::installed(QStringList *problems) const
{
    QList<ComponentReceipt> found;
    const QDir home(mHome);
    const auto filter = QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks;
    for (const auto &component : home.entryInfoList(filter, QDir::Name)) {
        if (component.fileName().startsWith(QLatin1Char('.')))
            continue;
        const QDir versions(component.absoluteFilePath());
        for (const auto &version : versions.entryInfoList(filter, QDir::Name)) {
            const auto folder = version.absoluteFilePath();
            const auto skip = [&](const QString &reason) {
                if (problems)
                    problems->append(QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(folder), reason));
            };
            QFile file(QDir(folder).filePath(ComponentReceipt::fileName()));
            if (!file.open(QIODevice::ReadOnly) || file.size() > (qint64(8) << 20)) {
                skip(text("It has no receipt, so it is not used."));
                continue;
            }
            QString why;
            auto receipt = ComponentReceipt::fromJson(file.readAll(), &why);
            if (!receipt) {
                skip(why);
                continue;
            }
            if (receipt->id != component.fileName() || receipt->version != version.fileName()) {
                skip(text("Its receipt is for another component or version, so it is not used."));
                continue;
            }
            receipt->folder = folder;
            found.append(*receipt);
        }
    }
    return found;
}

QList<ComponentReceipt> ComponentStore::active(QStringList *problems) const
{
    QList<ComponentReceipt> latest;
    for (const auto &receipt : installed(problems)) {
        const auto same = std::find_if(latest.begin(), latest.end(), [&](const ComponentReceipt &other) {
            return other.id == receipt.id;
        });
        if (same == latest.end())
            latest.append(receipt);
        else if (receipt.installedAt >= same->installedAt) // Both are UTC in ISO 8601, so text order is time order.
            *same = receipt;
    }
    return latest;
}

QList<ComponentReceipt> ComponentStore::versionsOf(const QString &id) const
{
    QList<ComponentReceipt> versions;
    for (const auto &receipt : installed())
        if (receipt.id == id)
            versions.append(receipt);
    return versions;
}

bool ComponentStore::isInstalled(const QString &id, const QString &version) const
{
    for (const auto &receipt : installed())
        if (receipt.id == id && receipt.version == version)
            return true;
    return false;
}

QString ComponentStore::sha256Of(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return {};
    return QString::fromLatin1(hash.result().toHex());
}

QString ComponentStore::changedSinceInstall(const ComponentReceipt &receipt, const QString &relativePath)
{
    for (const auto &file : receipt.files) {
        if (file.path != relativePath)
            continue;
        const QFileInfo info(QDir(receipt.folder).filePath(relativePath));
        if (info.isSymLink() || !info.isFile())
            return text("It is no longer the file that was installed.");
        if (info.size() != file.size || sha256Of(info.absoluteFilePath()) != file.sha256)
            return text("It was changed after it was installed, so it is not loaded. "
                        "Remove the plugin and install it again.");
        return {};
    }
    return text("It was added after installation and is not in the receipt, so it is not loaded.");
}

QString ComponentStore::changedSinceInstall(const ComponentReceipt &receipt)
{
    QSet<QString> listed;
    for (const auto &file : receipt.files) {
        listed.insert(file.path);
        if (const auto why = changedSinceInstall(receipt, file.path); !why.isEmpty())
            return QStringLiteral("%1: %2").arg(file.path, why);
    }
    // Nothing else may be there: a library added later would be loaded with the rest.
    const QDir folder(receipt.folder);
    QDirIterator walk(receipt.folder, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                      QDirIterator::Subdirectories);
    while (walk.hasNext()) {
        const QFileInfo entry(walk.next());
        const auto relative = folder.relativeFilePath(entry.filePath());
        if (entry.isDir() && !entry.isSymLink())
            continue;
        if (relative == ComponentReceipt::fileName() || listed.contains(relative))
            continue;
        return QStringLiteral("%1: %2").arg(relative, changedSinceInstall(receipt, relative));
    }
    return {};
}

bool ComponentStore::remove(const QString &id, const QString &version, QString *why)
{
    const auto folder = folderFor(id, version);
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
        if (why)
            *why = text("That version is not installed.");
        return false;
    }
    if (!QDir(folder).removeRecursively()) {
        if (why)
            *why = text("Some of its files could not be deleted. Close what is using them and try again.");
        return false;
    }
    // Succeeds only when no other version is left.
    QDir(mHome).rmdir(id);
    return true;
}

void ComponentStore::sweepIncoming() const
{
    QDir(incoming()).removeRecursively();
}

void ComponentStore::sweepSuperseded() const
{
    const auto inUse = active();
    for (const auto &receipt : installed()) {
        const bool kept = std::any_of(inUse.begin(), inUse.end(), [&](const ComponentReceipt &other) {
            return other.id == receipt.id && other.version == receipt.version;
        });
        if (!kept)
            QDir(receipt.folder).removeRecursively();
    }
}

bool ComponentStore::revoke(const QString &id, const QString &version, const QString &date,
                            const QString &reason, QString *why)
{
    const auto folder = folderFor(id, version);
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
        if (why)
            *why = text("That version is not installed.");
        return false;
    }
    const QDir aside(QDir(mHome).filePath(kRevokedFolder + QLatin1Char('/') + id));
    const auto target = aside.filePath(version);
    QDir(target).removeRecursively(); // What an earlier revocation of the same version left.
    if (!QDir().mkpath(aside.path()) || !QDir().rename(folder, target)) {
        // It cannot be moved. Without its receipt no program uses the folder.
        if (QFile::remove(QDir(folder).filePath(ComponentReceipt::fileName())))
            return true;
        if (why)
            *why = text("Its files could not be moved out of use.");
        return false;
    }
    QDir(mHome).rmdir(id); // Succeeds only when no other version is left.
    QSaveFile note(QDir(target).filePath(kRevokedNote));
    const auto json = QJsonDocument(QJsonObject{{QStringLiteral("schema"), QStringLiteral("hydrocouple.revoked/1")},
                                                {QStringLiteral("id"), id},
                                                {QStringLiteral("version"), version},
                                                {QStringLiteral("date"), date},
                                                {QStringLiteral("reason"), reason}})
                          .toJson();
    if (note.open(QIODevice::WriteOnly) && note.write(json) == json.size())
        note.commit();
    return true;
}

QList<RevokedVersion> ComponentStore::revoked() const
{
    QList<RevokedVersion> found;
    const auto filter = QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks;
    const QDir root(QDir(mHome).filePath(kRevokedFolder));
    for (const auto &component : root.entryInfoList(filter, QDir::Name)) {
        const QDir versions(component.absoluteFilePath());
        for (const auto &version : versions.entryInfoList(filter, QDir::Name)) {
            RevokedVersion item{component.fileName(), version.fileName(), {}, {}, version.absoluteFilePath()};
            QFile note(QDir(item.folder).filePath(kRevokedNote));
            if (note.open(QIODevice::ReadOnly) && note.size() <= (qint64(1) << 20)) {
                const auto object = QJsonDocument::fromJson(note.readAll()).object();
                item.date = object.value(QStringLiteral("date")).toString();
                item.reason = object.value(QStringLiteral("reason")).toString();
            }
            found.append(item);
        }
    }
    return found;
}

bool ComponentStore::removeRevoked(const QString &id, const QString &version, QString *why)
{
    const QDir component(QDir(mHome).filePath(kRevokedFolder + QLatin1Char('/') + id));
    if (!validNames(id, version) || !QDir(component.filePath(version)).removeRecursively()) {
        if (why)
            *why = text("Some of its files could not be deleted. Close what is using them and try again.");
        return false;
    }
    // Each succeeds only when nothing else is left in it.
    QDir(mHome).rmdir(kRevokedFolder + QLatin1Char('/') + id);
    QDir(mHome).rmdir(kRevokedFolder);
    return true;
}

} // namespace openswmmvis
