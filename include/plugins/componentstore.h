/**
 * @file componentstore.h
 * @brief The per-user folder that holds components installed from the HydroCouple Registry.
 *
 * One folder per installed version, `<home>/<id>/<version>/`, each with a receipt that says
 * what was installed, from where, and the SHA-256 of every file put there. SWMMVis, the
 * OpenSWMM engine it hosts and the OpenSWMM MCP server read the same folder, so its layout
 * is a contract between them and is not changed lightly.
 */
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace openswmmvis
{

/// One downloaded file a version was installed from.
struct ReceiptArtifact {
    QString url;    ///< The address it was requested from.
    QString sha256; ///< 64 lower-case hexadecimal digits, as the signed catalogue gave it.
    qint64 size = 0;
};

/// One file of an installed version.
struct ReceiptFile {
    QString path;   ///< Relative to the version folder, with '/'.
    QString sha256; ///< Of the file as it was installed.
    qint64 size = 0;
};

/// What `receipt.json` in a version folder says.
struct ComponentReceipt {
    QString id;
    QString version;
    QString tier;           ///< The tier the catalogue gave this version when it was installed.
    QString repository;     ///< The source repository the catalogue names.
    QStringList kinds;      ///< The kinds of its parts.
    qint64 indexSequence = 0; ///< The sequence of the catalogue it was installed from.
    QString installedAt;    ///< UTC, ISO 8601.
    QString installedBy;    ///< The program and version that installed it.
    QList<ReceiptArtifact> artifacts;
    QList<ReceiptFile> files;
    QString folder;         ///< The version folder, absolute. Not written to the file.

    static QString schema() { return QStringLiteral("hydrocouple.receipt/1"); }
    static QString fileName() { return QStringLiteral("receipt.json"); }
    QByteArray toJson() const;
    /// Reads a receipt strictly; `why` says what is wrong with a file that is refused.
    static std::optional<ComponentReceipt> fromJson(const QByteArray &json, QString *why = nullptr);
};

/// A version the registry revoked, as it is kept out of use on this computer.
struct RevokedVersion {
    QString id;
    QString version;
    QString date;   ///< The day the registry revoked it.
    QString reason; ///< Why, in the registry's words.
    QString folder; ///< Where its files were moved. Nothing is loaded from there.
};

class ComponentStore
{
public:
    /// A store at `home`; the folder is made when something is first installed.
    explicit ComponentStore(const QString &home = defaultHome());

    /// `HYDROCOUPLE_COMPONENTS_HOME` if set; otherwise `hydrocouple/components` under the
    /// per-user data folder (`~/Library/Application Support` on macOS,
    /// `${XDG_DATA_HOME:-~/.local/share}` on Linux, `%LOCALAPPDATA%` on Windows).
    static QString defaultHome();
    /// The store every part of SWMMVis shares.
    static ComponentStore *instance();

    QString home() const { return mHome; }
    /// Where a download is kept until every check has passed. Inside `home`, so that
    /// activation is one rename on one file system.
    QString incoming() const;
    /// `<home>/<id>/<version>`, or nothing when either name could leave the store.
    QString folderFor(const QString &id, const QString &version) const;
    /// Whether an identifier and a version are safe as folder names.
    static bool validNames(const QString &id, const QString &version);

    /// Every installed version with a readable receipt that matches its folder. A folder
    /// whose receipt is missing, unreadable or names another id or version is reported in
    /// `problems` and left out: nothing is loaded from it.
    QList<ComponentReceipt> installed(QStringList *problems = nullptr) const;
    /// The installed versions of one component, highest folder name last.
    QList<ComponentReceipt> versionsOf(const QString &id) const;
    /// The version of each component that is in use: the one installed last. An update
    /// replaces the version before it; this decides while the older one is still on disk.
    QList<ComponentReceipt> active(QStringList *problems = nullptr) const;
    bool isInstalled(const QString &id, const QString &version) const;

    /// Empty when the file is in the receipt and its bytes still have the receipt's SHA-256.
    /// Otherwise one sentence saying why it must not be loaded.
    static QString changedSinceInstall(const ComponentReceipt &receipt, const QString &relativePath);

    /// Empty while the version folder holds exactly the files of its receipt, each with the
    /// receipt's SHA-256. Otherwise one sentence naming the first file that differs. For a
    /// loader that is handed the whole folder.
    static QString changedSinceInstall(const ComponentReceipt &receipt);
    /// The SHA-256 of a file in lower-case hexadecimal, or nothing if it cannot be read.
    static QString sha256Of(const QString &file);

    /// Delete one installed version and, if it was the last, the component's folder.
    bool remove(const QString &id, const QString &version, QString *why = nullptr);
    /// Delete what an interrupted installation left in `incoming()`.
    void sweepIncoming() const;
    /// Delete every version that a later installation of the same component replaced.
    void sweepSuperseded() const;

    /// Take an installed version out of use. Its folder moves to `.revoked` inside `home`,
    /// where no program looks, with the reason beside it. If it cannot be moved its receipt
    /// is deleted instead, and a folder without a receipt is used by no program.
    bool revoke(const QString &id, const QString &version, const QString &date, const QString &reason,
                QString *why = nullptr);
    /// What `revoke` moved aside and the user has not deleted yet.
    QList<RevokedVersion> revoked() const;
    /// Delete the files of a revoked version.
    bool removeRevoked(const QString &id, const QString &version, QString *why = nullptr);

private:
    QString mHome;
};

} // namespace openswmmvis
