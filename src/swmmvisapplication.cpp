/**
 * @file      swmmvisapplication.cpp
 * @brief     Qt resources, and the main window during application startup.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @details
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QStyleFactory>
#include <QPalette>
#include <QScreen>
#include <QTimer>
#include <QDialog>
#include <QEvent>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <exception>
// #ifdef Q_OS_WIN
// #include <windows.h> // for Sleep
// #endif

#include "version.h"
#include "swmmvisapplication.h"
#include "swmmvis.h"
#include "project/examplesseeder.h"
#include "swmmvissplashscreen.h"
#include "core/gisdatapaths.h"
#include "core/preferencesmanager.h"
#include "ui/dialogs/licenseagreementdialog.h"
#include "ui/dialogs/dialoglayoutwatcher.h"
#include "ui/dialogs/dialogregistry.h"
#include "ui/theme/chromestyle.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/tooltipformatter.h"
#include "platform/macoswindowutils.h"

/* \class SWMMVisCoreApplication
 * \brief The SWMMVisCoreApplication class is a subclass of QCoreApplication.
 *
 * The SWMMVisCoreApplication class is a subclass of QCoreApplication.
 * It is used to handle the core functionality of the SWMM application.
 */
SWMMVisCoreApplication::SWMMVisCoreApplication(int &argc, char *argv[])
    : QCoreApplication(argc, argv)
{
    setupBundledGisDataPaths();

    setOrganizationName("hydrocouple");
    setOrganizationDomain("calebbuahin.github.io");

    QString version = QString("%1").arg(SWMM_VERSION);
    setApplicationVersion(version);
    setApplicationName("SWMMVis Stormwater Management Model");
}

/*
 * \brief SWMMVisCoreApplication::~SWMMVisCoreApplication
 * The destructor for the SWMMVisCoreApplication class.
 */
SWMMVisCoreApplication::~SWMMVisCoreApplication() {}

bool SWMMVisApplication::notify(QObject *receiver, QEvent *event)
{
    try {
        return QApplication::notify(receiver, event);
    } catch (const std::exception &e) {
        reportHandlerException(receiver, QString::fromUtf8(e.what()));
    } catch (...) {
        reportHandlerException(receiver, QStringLiteral("non-standard exception"));
    }
    return false;
}

void SWMMVisApplication::reportHandlerException(QObject *receiver, const QString &what)
{
    const QString where =
        receiver ? QString::fromLatin1(receiver->metaObject()->className()) : QStringLiteral("?");
    qCritical("SWMMVis: exception escaped an event handler (%s): %s", qPrintable(where),
              qPrintable(what));
    // One dialog per burst — a handler that throws on every paint or timer
    // tick would otherwise bury the user in message boxes. Deferred so the
    // box is not raised from inside notify().
    static QElapsedTimer sinceLast;
    if (sinceLast.isValid() && sinceLast.elapsed() < 10000)
        return;
    sinceLast.start();
    QTimer::singleShot(0, this, [where, what]() {
        QMessageBox::critical(nullptr, tr("Internal error"),
                              tr("An error escaped an event handler in %1:\n%2\n\n"
                                 "The application kept running; the message is in the log. "
                                 "Save your work and consider restarting.")
                                  .arg(where, what));
    });
}

/*
 * \brief SWMMVisApplication::SWMMVisApplication
 * \param argc The number of arguments passed to the application.
 * \param argv The arguments passed to the application.
 */
SWMMVisApplication::SWMMVisApplication(int &argc, char *argv[])
    : QApplication(argc, argv), mSWMMVisGUI(nullptr), mSWMMVisSplashScreen(nullptr)
{
    // MUST run before the main window is built. PROJ caches its data search
    // paths when a PJ_CONTEXT is first created, so GDAL_DATA/PROJ_DATA have to
    // be in the environment before ANY GDAL/PROJ call. The SWMMVis constructor
    // pumps events (see main.cpp) and can create a MapCanvas, which creates a
    // PROJ context — so constructing it in the member-initializer list, as this
    // did previously, published the paths too late. On macOS/Linux a
    // system-installed PROJ masked the mistake; on Windows there is no system
    // proj.db and every CRS lookup came back empty.
    setupBundledGisDataPaths();

    // Identity MUST precede the main-window construction: SWMMVis's ctor
    // builds QSettings members and (via the Welcome screen) resolves
    // QStandardPaths::AppLocalDataLocation, both of which key off the
    // org/app names. Setting them after `new SWMMVis()` (as this did
    // previously) made those resolve against Qt defaults, splitting the
    // app's settings across two files.
    setOrganizationName("hydrocouple");
    setOrganizationDomain("calebbuahin.github.io");

    QString version = QString("%1").arg(SWMM_VERSION);
    setApplicationVersion(version);
    setApplicationName("SWMMVis Stormwater Management Model");
    setApplicationDisplayName("SWMM");

    // One app icon everywhere: the transparent artwork. Windows and Linux give it to every
    // window; on macOS it is what the Dock shows while the app runs, since macOS 26 draws a
    // bundle .icns that does not fill the rounded square on a gray plate.
    setWindowIcon(QIcon(QStringLiteral(":/swmmvis/AppIcon")));

    // A manual-figure capture run gets its own QSettings scope. The app
    // persists UI state as you use it — the ribbon remembers its last tab, the
    // dialogs their last page and geometry — so without this a figure would
    // depend on whatever the developer last clicked, and the run would write
    // its own navigation back over their preferences. An empty scope also
    // means every figure shows the shipped defaults, which is what the manual
    // is documenting. Must precede `new SWMMVis()` for the same reason the
    // names above do.
    // Isolate by redirecting the settings FILE, never by renaming the
    // application: the name reaches the screen. Suffixing it put
    // "SWMMVis Stormwater Management Model (figure capture)" in the Style
    // Manager's library path, in a figure bound for the published manual.
    if (qEnvironmentVariableIsSet("SWMMVIS_CAPTURE_MANIFEST")) {
        // Beside run.json, so everything one capture run produces — figures,
        // report, the settings it navigated with — is in one reviewable place.
        const QString manifest = qEnvironmentVariable("SWMMVIS_CAPTURE_MANIFEST");
        QString scope;
        if (QFile f(manifest); f.open(QIODevice::ReadOnly)) {
            scope = QJsonDocument::fromJson(f.readAll())
                        .object()
                        .value(QStringLiteral("defaults"))
                        .toObject()
                        .value(QStringLiteral("outDir"))
                        .toString();
        }
        if (scope.isEmpty())
            scope = QFileInfo(manifest).absolutePath();
        QDir().mkpath(scope);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, scope);

        // Wipe the scope too: it survives between capture runs, so without
        // this a figure still inherits the ribbon tab or dialog page the
        // PREVIOUS run left behind.
        QSettings().clear();
    }

    // Seed bundled examples into the per-user data dir before the Welcome
    // screen (built inside the SWMMVis ctor) scans for them.
    openswmmvis::project::examples::preferredExamplesDir(version);

    // Interface modernization V2: Fusion under a proxy that draws indicators, arrows and dock
    // title glyphs from the design tokens (ui/theme/chromestyle.h). Installed before the main
    // window is built, so widgets that capture style() while it is built (the document tab bar)
    // take this style rather than the platform's.
    this->setStyle(new openswmmvis::ui::ChromeStyle(QStyleFactory::create("Fusion")));

    mSWMMVisGUI = new SWMMVis();

    // UI redesign P2 — install the token-driven chrome theme on top of
    // Fusion. Mode comes from the persisted appearance preference;
    // "System" follows the OS light/dark appearance live.
    {
        auto *theme = openswmmvis::ui::ThemeManager::instance();
        theme->setMode(openswmmvis::ui::ThemeManager::modeFromString(
            PreferencesManager::instance()->appearanceMode()));
        // Review A-21 — high contrast and reduced motion follow the system unless overridden.
        theme->setContrastPreference(openswmmvis::ui::ThemeManager::preferenceFromString(
            PreferencesManager::instance()->appearanceHighContrast()));
        theme->setMotionPreference(openswmmvis::ui::ThemeManager::preferenceFromString(
            PreferencesManager::instance()->appearanceReduceMotion()));

        // A figure-capture run overrides the restored mode: the manual is
        // captured on light (docs/manual/README.md), and the restored
        // preference in a freshly cleared scope is "System", which on a
        // dark-mode Mac produced dark figures. This has to sit AFTER the
        // restore above — setting it earlier just gets overwritten here — and
        // before the window is built, since apply() cannot restyle chrome that
        // already exists.
        if (qEnvironmentVariableIsSet("SWMMVIS_CAPTURE_MANIFEST")) {
            theme->setMode(openswmmvis::ui::ThemeManager::Mode::Light);
            theme->setContrastPreference(openswmmvis::ui::ThemeManager::Preference::Off);
        }

        theme->apply();
    }

    // Keep every QDialog stacked above the main window. The filter reparents
    // orphaned dialogs to the main window and raises them on show so a click
    // on the main window cannot bury them.
    installEventFilter(this);

    // Iteration 2 (D1) — automatic dialog layout persistence: restore on
    // first Show / save on Hide-Close for every NAMED top-level QDialog
    // (see dialoglayoutwatcher.h). A separate filter so the macOS
    // stacking logic above stays untangled from persistence.
    installEventFilter(new openswmmvis::ui::DialogLayoutWatcher(this));

    // One layout for every tooltip: a readable width, a bold title, paragraphs and lists.
    installEventFilter(new openswmmvis::ui::ToolTipFormatter(this));

    // Register of open modeless dialogs in most-recently-used order. Feeds
    // the Window menu (so a dialog dragged onto a since-disconnected monitor
    // is still reachable) and, when the Qt stacking mode is selected, the
    // raise-on-activate pass that replaces the AppKit child-window
    // attachment. Mode is resolved once here — see dialogregistry.h.
    {
        auto *registry = openswmmvis::ui::DialogRegistry::instance();
        registry->setStackingMode(openswmmvis::ui::DialogRegistry::configuredStackingMode());
        installEventFilter(registry);
    }

    //set up splash screen
    QPixmap pixmap(":/swmmvis/splashscreen");

    if (QScreen *screen = QGuiApplication::primaryScreen()) {
        pixmap.setDevicePixelRatio(screen->devicePixelRatio());
    }

    int w = 600 * pixmap.devicePixelRatioF();
    int h = 400 * pixmap.devicePixelRatioF();

    mSWMMVisSplashScreen =
        new SWMMVisSplashScreen(pixmap.scaled(w, h, Qt::KeepAspectRatio, Qt::SmoothTransformation));

    // Force splash screen to start on primary screen
    if (QScreen *screen = QGuiApplication::primaryScreen()) {
        const QPoint currentDesktopsCenter = screen->availableGeometry().center();
        mSWMMVisSplashScreen->move(currentDesktopsCenter - mSWMMVisSplashScreen->rect().center());
    }

    mSWMMVisSplashScreen->show();

    //!Read settings
    mSWMMVisSplashScreen->onShowMessage("Reading Application Settings");
    printf("Reading Application Settings\n");

    //!Load components
    mSWMMVisSplashScreen->onShowMessage("Loading Component Libraries");
    printf("Loading Component Libraries\n");

    //     int ms = 5000;

    // #ifdef Q_OS_WIN
    //     Sleep(uint(ms));
    // #else

    //     struct timespec ts = { ms / 1000, (ms % 1000) * 1000 * 1000 };
    //     nanosleep(&ts, NULL);
    // #endif

    mSWMMVisSplashScreen->finish(mSWMMVisGUI);
    mSWMMVisGUI->show();

    // Defer license check until after the event loop starts so macOS has
    // activated the app and the dialog reliably appears in the foreground.
    QTimer::singleShot(0, this, [this]() {
        // A figure-capture run runs in its own, empty settings scope, so this
        // prompt would fire on every run — and declining it quits the app, so
        // the capture would take itself down before reaching its second
        // figure. The license figures are captured from an explicit manifest
        // row instead.
        if (qEnvironmentVariableIsSet("SWMMVIS_CAPTURE_MANIFEST"))
            return;

        if (LicenseAgreementDialog::shouldShowOnStartup()) {
            LicenseAgreementDialog dlg(mSWMMVisGUI);
            if (dlg.exec() != QDialog::Accepted)
                quit();
        }
    });
}

/*
 * \brief SWMMVisApplication::~SWMMVisApplication
 * The destructor for the SWMMVisApplication class.
 */
SWMMVisApplication::~SWMMVisApplication() {}

bool SWMMVisApplication::eventFilter(QObject *watched, QEvent *event)
{
#ifdef Q_OS_MACOS
    // Balance attachAsChildWindow: AppKit requires removeChildWindow before a
    // child window is ordered out or closed, and Qt's cocoa backend doesn't
    // know about the attachment. Close fires before the platform hide (clean
    // detach); Hide is the fallback for dialogs hidden without a Close event
    // (QDialog::done() paths) — detachFromParentWindow re-orders-out in that
    // case so the window can't linger glued above the main window.
    if (event->type() == QEvent::Close || event->type() == QEvent::Hide) {
        if (auto *dlg = qobject_cast<QDialog *>(watched)) {
            if (dlg->isWindow())
                openswmmvis::platform::detachFromParentWindow(dlg);
        }
    }
#endif
    if (event->type() == QEvent::Show) {
        if (auto *dlg = qobject_cast<QDialog *>(watched)) {
            // Only act on top-level dialogs — embedded QDialog widgets in a
            // layout are not what we're trying to keep on top.
            if (dlg->isWindow()) {
                // Defer until after the Show is processed so we operate on the
                // realized platform window. raise()+activateWindow() brings the
                // dialog above the main window without the always-on-top hint
                // (which would also stay above other apps).
                QTimer::singleShot(0, dlg, [dlg]() {
                    dlg->raise();
                    dlg->activateWindow();
#ifdef Q_OS_MACOS
                    // Keep non-modal dialogs stacked above the main window in
                    // open order by attaching them as native NSWindow child
                    // windows (idempotent; balanced by the detach on Close/Hide
                    // above). The attachment was once removed (5d43e28) blaming
                    // an app-wide input freeze, but the actual freeze was the
                    // modal-exec-during-mousepress QNSView button latch, fixed
                    // separately by firing pickers on mouse RELEASE (ddca63d).
                    // If a freeze reappears, first look for a dialog shown from
                    // inside a mousePressEvent before suspecting this.
                    //
                    // Skipped entirely in QtRaiseOnActivate mode, where
                    // DialogRegistry re-raises dialogs on activation instead —
                    // no native gluing, so a dialog can never be dragged
                    // off-screen by the window it happens to be attached to.
                    using openswmmvis::ui::DialogRegistry;
                    const bool nativeStacking = DialogRegistry::instance()->stackingMode() ==
                                                DialogRegistry::StackingMode::NativeChildWindow;
                    if (nativeStacking && dlg->windowModality() == Qt::NonModal)
                        openswmmvis::platform::attachAsChildWindow(dlg);
#endif
                    // Restore the whole plot stack after the new window has
                    // been raised and (on macOS) attached to its native host.
                    auto *registry = openswmmvis::ui::DialogRegistry::instance();
                    if (registry->openDialogs().contains(dlg))
                        registry->raiseAllInOrder();
                });
            }
        }
    }
    return QApplication::eventFilter(watched, event);
}
