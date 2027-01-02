/**
 * @file registrycatalog.h
 * @brief The HydroCouple Registry index, parsed and checked, as plain data.
 * @details The index is one JSON file (schema `hydrocouple.registry-index/1`) that lists
 * components, plugins and assistant skills with the tier the registry gave each one. Every
 * string in it is written by a listing's author: views must show it as plain text and may
 * only make a link from an HTTPS address.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <optional>

namespace openswmmvis
{
/** @brief One downloadable file of a part, as the author's release manifest states it. */
struct RegistryArtifact {
    QString platform; ///< "macos", "linux", "windows" or "any".
    QString arch;     ///< Processor architecture; empty when the file fits any.
    QString url;      ///< HTTPS address on the author's release host.
    QString sha256;   ///< 64 lower-case hexadecimal digits.
    qint64 size = 0;  ///< Bytes.
    /// For a compiled file: the C++ toolchain it was built with. A SWMMVis extension's file has
    /// its SDK's compiler ABI in lower case; any other file has the toolchain piece of the
    /// engine's compatibility key. Empty when the file names none.
    QString toolchain;
};

/** @brief One part of a component; each part attaches in exactly one way. */
struct RegistryPart {
    QString kind;                     ///< Token from the index's `kinds` list.
    QList<RegistryArtifact> artifacts; ///< Files of this part; empty for built-in parts.
    QString installMethod;            ///< "pip" for a Python part; otherwise empty.
    QString installRequirement;       ///< The package requirement for `installMethod`.
    QHash<QString, QString> compatibility; ///< What the part was built against, by key.
    QString skill;                    ///< The skill's name, for an assistant-skill part.
};

/** @brief One listing: the registry's entry joined with the author's release manifest. */
struct RegistryComponent {
    QString id;               ///< Reverse-domain identifier, unique in the index.
    QString repository;       ///< HTTPS address of the source repository.
    QStringList maintainers;  ///< Names or handles the author gave.
    QString function;         ///< Token from the index's `functions` list.
    QStringList domains;      ///< Tokens from the index's `domains` list.
    QStringList keywords;     ///< Free search words.
    QString tier;             ///< One of RegistryCatalog::tiers().
    QString caption;          ///< Display name.
    QString description;      ///< One paragraph.
    QString version;          ///< Version of the listed release.
    QString vendor;           ///< Author or organization.
    QString license;          ///< SPDX identifier.
    QString url;              ///< Project page; may be empty.
    QString citation;         ///< Address of the citation; may be empty.
    QList<RegistryPart> parts; ///< At least one.
    QByteArray manifestJson;  ///< The release manifest as the index gave it, as JSON text.

    /** @brief The kinds of this listing's parts, each once, in the order listed. */
    QStringList kinds() const;
};

/** @brief What a listing is compared with: this computer and what SWMMVis runs on it. */
struct RegistryHost {
    QString platform; ///< "macos", "linux" or "windows".
    QString arch;     ///< "arm64" or "x86_64".
    /// Compatibility keys this copy of SWMMVis can vouch for, such as its engine's. A key a
    /// listing names that is absent here cannot be compared before installation.
    QHash<QString, QString> compatibility;
    /// The C++ toolchain of the engine SWMMVis runs, as the toolchain piece of the engine's
    /// compatibility key. Empty when the engine does not say; a file that names a toolchain
    /// cannot then be compared before installation.
    QString toolchain;
    /// The compiler ABI of this copy's extension SDK, in lower case; what a SWMMVis extension's
    /// file is compared with. Empty when it is not known.
    QString sdkToolchain;

    /** @brief The toolchain a file of a part of this kind must have been built with. */
    const QString &toolchainFor(const QString &kind) const
    {
        return kind == QLatin1String("gui-extension") ? sdkToolchain : toolchain;
    }

    /**
     * @brief The computer SWMMVis is running on.
     *
     * It carries this copy's extension SDK, as `swmmvisSdkApi`, `qt` and `sdkToolchain`. It
     * carries the engine's compatibility key, as `engineApi` and `toolchain`, once
     * setEngineCompatibilityKey() has been given one.
     */
    static RegistryHost current();

    /**
     * @brief Tell every later current() the compatibility key of the engine SWMMVis runs.
     * @param key `openswmm-engine-compat/<n>:<api hash>:<toolchain>`, as
     *     `swmm_engine_compatibility_key()` returns it. Anything else, or an empty text, leaves
     *     current() without a key to compare with.
     */
    static void setEngineCompatibilityKey(const QString &key);
};

/** @brief Whether a listing has a file for a given computer. */
struct RegistryFit {
    enum class Verdict {
        NothingToInstall, ///< No part carries a file or an install step: it is built in.
        Fits,             ///< Every part has a file for this computer and every key agrees.
        Unchecked,        ///< A file is offered, but a key it names cannot be compared here.
        OtherSystem,      ///< No file for this operating system.
        OtherProcessor,   ///< No file for this processor.
        OtherBuild        ///< Built against something else than what SWMMVis runs.
    };
    Verdict verdict = Verdict::NothingToInstall;
    QString text; ///< One short phrase for a list cell or a detail line.

    /** @brief True if an install may be attempted on this computer. */
    bool offersAFile() const { return verdict == Verdict::Fits || verdict == Verdict::Unchecked; }

    /**
     * @param[in] component The listing.
     * @param[in] host The computer and what SWMMVis runs on it.
     * @return The worst verdict over the listing's parts.
     */
    static RegistryFit of(const RegistryComponent &component, const RegistryHost &host);
};

/** @brief A parsed index. Immutable after parse(). */
/// One version the registry has revoked.
struct RegistryRevocation {
    QString id;
    QString version;
    QString date;   ///< The day it was revoked, as the registry wrote it.
    QString reason; ///< Why, in the registry's words. Plain text.
};

class RegistryCatalog
{
public:
    /** @brief The only schema this reader accepts. */
    static QString schema() { return QStringLiteral("hydrocouple.registry-index/1"); }
    /** @brief The tiers this version knows, from most to least checked. A listing with any other
     * tier is read as "community", so a later registry can add one. */
    static QStringList tiers();

    /** @brief Read an index, refusing anything that is not one.
     * @param[in] json The file's bytes.
     * @param[out] error If given, set to the reason for a refusal; cleared on success.
     * @return The catalogue, or nothing if the file is not a well-formed index. One malformed
     * listing refuses the whole file, so a damaged or altered index is never shown in part. */
    static std::optional<RegistryCatalog> parse(const QByteArray &json, QString *error = nullptr);

    /** @brief The registry's counter for this index; a newer index has a higher one. */
    qint64 sequence() const { return mSequence; }
    /** @brief The date the index was built, as the index states it (YYYY-MM-DD). */
    QString generated() const { return mGenerated; }
    const QList<RegistryComponent> &components() const { return mComponents; }
    /** @brief The listing with this identifier, or null. Valid while the catalogue lives. */
    const RegistryComponent *find(const QString &id) const;
    /// Versions the registry has revoked; empty for an index from before it listed them.
    const QList<RegistryRevocation> &revoked() const { return mRevoked; }
    /// The revocation of one version, or nothing.
    const RegistryRevocation *revocation(const QString &id, const QString &version) const;

    /** @brief Display label of a token.
     * @param[in] list "kinds", "functions", "domains" or "tiers".
     * @param[in] token The token to look up.
     * @return The index's label, or the token itself when the index has none. */
    QString label(const QString &list, const QString &token) const;
    /** @brief The index's one-line description of a token, or empty. */
    QString description(const QString &list, const QString &token) const;
    /** @brief The tokens of one list that the index defines, in the index's order. */
    QStringList tokens(const QString &list) const;

private:
    struct Category {
        QString label;
        QString description;
    };
    qint64 mSequence = 0;
    QString mGenerated;
    QList<RegistryComponent> mComponents;
    QList<RegistryRevocation> mRevoked;
    QHash<QString, QHash<QString, Category>> mCategories;
    QHash<QString, QStringList> mCategoryOrder;
};
}
