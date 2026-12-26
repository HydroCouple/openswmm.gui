/**
 * @file      test_culvertcodedialog.cpp
 * @brief     The culvert code chooser: a heading per family and a tile per code, the current code
 *            selected and kept in view, unsuited codes dimmed, the HDS-5 source described, OK /
 *            Cancel / double-click / Enter, whole labels at the opening size, and the size kept
 *            between openings.
 *
 * Workplan: workplans/CULVERT_CODE_EDITOR_2026-12-06.md (slice 2)
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest>

#include "ui/dialogs/culvertcodedialog.h"
#include "ui/dialogs/dialoglayoutwatcher.h"
#include "ui/properties/culvertcodes.h"

#include <openswmm/engine/openswmm_links.h>

#include <QDialogButtonBox>
#include <QLabel>
#include <QListView>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextDocument>

using openswmmvis::ui::CulvertCodeDialog;
using openswmmvis::ui::CulvertConduit;

namespace
{
QListView *paletteOf(const QDialog &dialog)
{
    return dialog.findChild<QListView *>(QStringLiteral("culvertCodePalette"));
}

QModelIndex indexOf(const QListView *view, int code)
{
    const QAbstractItemModel *model = view->model();
    for (int row = 0; row < model->rowCount(); ++row) {
        const QModelIndex index = model->index(row, 0);
        if (!index.data(CulvertCodeDialog::HeadingRole).toBool() &&
            index.data(CulvertCodeDialog::CodeRole).toInt() == code)
            return index;
    }
    return {};
}

bool inView(const QListView *view, const QModelIndex &index)
{
    return index.isValid() && view->viewport()->rect().contains(view->visualRect(index));
}

QString detailsText(const QDialog &dialog)
{
    const auto *label = dialog.findChild<QLabel *>(QStringLiteral("culvertCodeDetails"));
    if (!label)
        return {};
    QTextDocument doc;
    doc.setHtml(label->text());
    return doc.toPlainText();
}

QSet<int> range(int from, int to)
{
    QSet<int> out;
    for (int code = from; code <= to; ++code)
        out.insert(code);
    return out;
}

QString outputDir()
{
    return qEnvironmentVariable("SWMMVIS_CULVERT_DIALOG_OUTPUT");
}
} // namespace

class TestCulvertCodeDialog : public QObject
{
    Q_OBJECT

    QTemporaryDir m_settingsDir;

private slots:
    void initTestCase()
    {
        QVERIFY(m_settingsDir.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
        QCoreApplication::setApplicationName(QStringLiteral("culvert-code-dialog-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    }

    void init() { QSettings().clear(); }

    /*! "(none)" first, then each family of culvertCodes() under its heading, in order. Headings
     *  cannot be chosen. */
    void headingsFollowTheFamilies()
    {
        CulvertCodeDialog dialog(0);
        const QListView *view = paletteOf(dialog);
        QVERIFY(view);
        QStringList expected{QStringLiteral("code 0")};
        QString family;
        for (const CulvertCodeInfo &info : culvertCodes()) {
            const QString group = QString::fromUtf8(info.group);
            if (group != family)
                expected << QStringLiteral("heading ") + group;
            family = group;
            expected << QStringLiteral("code %1").arg(info.code);
        }
        QStringList actual;
        const QAbstractItemModel *model = view->model();
        for (int row = 0; row < model->rowCount(); ++row) {
            const QModelIndex index = model->index(row, 0);
            if (index.data(CulvertCodeDialog::HeadingRole).toBool()) {
                actual << QStringLiteral("heading ") + index.data().toString();
                QVERIFY(!(index.flags() & Qt::ItemIsSelectable));
            } else {
                actual << QStringLiteral("code %1").arg(
                    index.data(CulvertCodeDialog::CodeRole).toInt());
                QVERIFY(index.flags() & Qt::ItemIsSelectable);
            }
        }
        QCOMPARE(actual, expected);
        QCOMPARE(actual.filter(QStringLiteral("heading ")).size(), 18);
    }

    void currentCodeInView_data()
    {
        QTest::addColumn<int>("code");
        for (int code : {0, 1, 30, 57})
            QTest::newRow(qPrintable(QString::number(code))) << code;
    }

    /*! The conduit's code is selected and in view when the chooser opens and after it is
     *  resized (the palette lays its tiles out again a moment later). */
    void currentCodeInView()
    {
        QFETCH(int, code);
        CulvertCodeDialog dialog(code);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QListView *view = paletteOf(dialog);
        QVERIFY(view);
        const QModelIndex index = indexOf(view, code);
        QVERIFY(index.isValid());
        QCOMPARE(view->currentIndex(), index);
        QVERIFY(view->selectionModel()->isSelected(index));
        QCOMPARE(dialog.selectedCode(), code);
        QTest::qWait(300);
        QTRY_VERIFY(inView(view, index));
        for (const QSize size : {QSize(960, 600), QSize(1500, 900)}) {
            dialog.resize(size);
            QTest::qWait(300);
            QTRY_VERIFY2(inView(view, index),
                         qPrintable(QStringLiteral("%1x%2").arg(size.width()).arg(size.height())));
        }
    }

    /*! It reopens at the size it was closed at, with the current code in view. The size fits
     *  the offscreen screen (800x600), which a restore clamps to. */
    void keepsItsSizeBetweenOpenings()
    {
        openswmmvis::ui::DialogLayoutWatcher watcher;
        qApp->installEventFilter(&watcher);
        const QSize closedAt(780, 560);
        {
            CulvertCodeDialog first(57);
            first.show();
            QVERIFY(QTest::qWaitForWindowExposed(&first));
            first.resize(closedAt);
            QTest::qWait(100);
            first.reject();
        }
        CulvertCodeDialog second(57);
        second.show();
        QVERIFY(QTest::qWaitForWindowExposed(&second));
        QCOMPARE(second.size(), closedAt);
        QTest::qWait(300);
        QListView *view = paletteOf(second);
        QTRY_VERIFY(inView(view, indexOf(view, 57)));
        qApp->removeEventFilter(&watcher);
    }

    void suitedFollowsTheConduitShape_data()
    {
        QTest::addColumn<int>("shape");
        QTest::addColumn<QSet<int>>("suited");       // empty: every code
        const QSet<int> faceControl = range(50, 52); // HDS-5 chart 56: non-rectangular sections
        QTest::newRow("circular") << int(SWMM_XSECT_CIRCULAR) << (range(1, 8) + range(48, 52));
        QTest::newRow("force main") << int(SWMM_XSECT_FORCE_MAIN) << (range(1, 8) + range(48, 52));
        QTest::newRow("box") << int(SWMM_XSECT_RECT_CLOSED) << (range(9, 29) + range(53, 57));
        QTest::newRow("horizontal ellipse")
            << int(SWMM_XSECT_HORIZ_ELLIPSE) << (range(30, 32) + faceControl);
        QTest::newRow("vertical ellipse")
            << int(SWMM_XSECT_VERT_ELLIPSE) << (range(33, 35) + faceControl);
        QTest::newRow("arch") << int(SWMM_XSECT_ARCH) << (range(36, 47) + faceControl);
        QTest::newRow("trapezoid, no chart") << int(SWMM_XSECT_TRAPEZOIDAL) << QSet<int>{};
        QTest::newRow("unknown") << -1 << QSet<int>{};
    }

    /*! Codes whose HDS-5 chart is for the conduit's barrel are suited; a barrel no chart covers,
     *  or an unknown one, leaves every code suited. "(none)" always is. */
    void suitedFollowsTheConduitShape()
    {
        QFETCH(int, shape);
        QFETCH(QSet<int>, suited);
        CulvertConduit conduit;
        conduit.xsectShape = shape;
        CulvertCodeDialog dialog(0, conduit);
        const QListView *view = paletteOf(dialog);
        QVERIFY(view);
        for (int code = 0; code <= 57; ++code) {
            const QModelIndex index = indexOf(view, code);
            QVERIFY(index.isValid());
            const bool want = code == 0 || suited.isEmpty() || suited.contains(code);
            QVERIFY2(index.data(CulvertCodeDialog::SuitedRole).toBool() == want,
                     qPrintable(QString::number(code)));
        }
    }

    /*! An unsuited tile is drawn differently from a suited one. */
    void unsuitedTilesAreDimmed()
    {
        const auto tileOf9 = [](int shape) {
            CulvertConduit conduit;
            conduit.xsectShape = shape;
            CulvertCodeDialog dialog(1, conduit);
            dialog.show();
            if (!QTest::qWaitForWindowExposed(&dialog))
                return QImage();
            QListView *view = paletteOf(dialog);
            const QModelIndex index = indexOf(view, 9);
            view->scrollTo(index);
            QTest::qWait(200);
            return view->viewport()->grab(view->visualRect(index)).toImage();
        };
        const QImage dimmed = tileOf9(SWMM_XSECT_CIRCULAR);
        const QImage suited = tileOf9(SWMM_XSECT_RECT_CLOSED);
        QVERIFY(!dimmed.isNull() && !suited.isNull());
        QVERIFY(dimmed != suited);
    }

    /*! The details name the HDS-5 chart and scale, a discontinued chart's edition, the barrels a
     *  code suits and, when it does not suit the conduit, the conduit's shape. */
    void detailsDescribeTheCode()
    {
        CulvertConduit conduit;
        conduit.xsectShape = SWMM_XSECT_CIRCULAR;
        CulvertCodeDialog dialog(9, conduit);
        QListView *view = paletteOf(dialog);
        QString text = detailsText(dialog);
        for (const char *want :
             {"Chart 8", "scale 1", "RECT_CLOSED", "CIRCULAR", "30-75 deg. wingwall flares"})
            QVERIFY2(text.contains(QLatin1String(want)), qPrintable(want + (" in: " + text)));
        view->setCurrentIndex(indexOf(view, 30));
        QCOMPARE(dialog.selectedCode(), 30);
        text = detailsText(dialog);
        for (const char *want : {"Chart 29", "scale 1", "2nd edition", "HORIZ_ELLIPSE"})
            QVERIFY2(text.contains(QLatin1String(want)), qPrintable(want + (" in: " + text)));
        view->setCurrentIndex(indexOf(view, 0));
        QVERIFY(detailsText(dialog).contains(QStringLiteral("(none)")));
    }

    /*! OK returns the chosen code; Cancel rejects; a double-click or Enter on a tile chooses it;
     *  clicking a heading chooses nothing. */
    void choosingACode()
    {
        {
            CulvertCodeDialog dialog(1);
            dialog.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dialog));
            QListView *view = paletteOf(dialog);
            view->setCurrentIndex(indexOf(view, 9));
            QCOMPARE(dialog.selectedCode(), 9);
            auto *buttons = dialog.findChild<QDialogButtonBox *>();
            QVERIFY(buttons && buttons->button(QDialogButtonBox::Ok));
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            QCOMPARE(dialog.result(), int(QDialog::Accepted));
            QCOMPARE(dialog.selectedCode(), 9);
        }
        {
            CulvertCodeDialog dialog(5);
            dialog.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dialog));
            QListView *view = paletteOf(dialog);
            view->setCurrentIndex(indexOf(view, 9));
            auto *buttons = dialog.findChild<QDialogButtonBox *>();
            QTest::mouseClick(buttons->button(QDialogButtonBox::Cancel), Qt::LeftButton);
            QCOMPARE(dialog.result(), int(QDialog::Rejected));
        }
        {
            CulvertCodeDialog dialog(1);
            dialog.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dialog));
            QListView *view = paletteOf(dialog);
            const QModelIndex heading = view->model()->index(indexOf(view, 9).row() - 1, 0);
            QVERIFY(heading.data(CulvertCodeDialog::HeadingRole).toBool());
            view->scrollTo(heading);
            QTest::qWait(200);
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {},
                              view->visualRect(heading).center());
            QCOMPARE(dialog.selectedCode(), 1);
            const QModelIndex tile = indexOf(view, 17);
            view->scrollTo(tile);
            QTest::qWait(200);
            // A double-click is a click and then the double-click event (QTest sends only the
            // latter to a widget).
            const QPoint at = view->visualRect(tile).center();
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at);
            QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, at);
            QCOMPARE(dialog.result(), int(QDialog::Accepted));
            QCOMPARE(dialog.selectedCode(), 17);
        }
        {
            CulvertCodeDialog dialog(1);
            dialog.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dialog));
            QListView *view = paletteOf(dialog);
            view->setFocus();
            view->setCurrentIndex(indexOf(view, 20));
            QTest::keyClick(view, Qt::Key_Return);
            QCOMPARE(dialog.result(), int(QDialog::Accepted));
            QCOMPARE(dialog.selectedCode(), 20);
        }
    }

    /*! A family heading is never chosen, but it is not disabled text: it is drawn in the palette's
     *  secondary text color (the theme's AA hint text), not the disabled one. Here the disabled
     *  text is nearly invisible and the secondary text dark. */
    void headingsAreReadable()
    {
        CulvertCodeDialog dialog(1);
        QPalette pal = dialog.palette();
        const QColor faint(0xdd, 0xdd, 0xdd);
        pal.setColor(QPalette::Base, Qt::white);
        pal.setColor(QPalette::Mid, faint); // the heading's rule
        pal.setColor(QPalette::Disabled, QPalette::WindowText, faint);
        pal.setColor(QPalette::Disabled, QPalette::Text, faint);
        pal.setColor(QPalette::PlaceholderText, QColor(0x55, 0x55, 0x55));
        dialog.setPalette(pal);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QListView *view = paletteOf(dialog);
        const QModelIndex heading = view->model()->index(1, 0);
        QVERIFY(heading.data(CulvertCodeDialog::HeadingRole).toBool());
        view->scrollTo(heading);
        QTest::qWait(200);
        const QImage row = view->viewport()->grab(view->visualRect(heading)).toImage();
        double darkest = 1.0;
        for (int y = 0; y < row.height(); ++y)
            for (int x = 0; x < row.width(); ++x)
                darkest = std::min(darkest, double(QColor(row.pixel(x, y)).lightnessF()));
        // #555555 has lightness 0.33; the disabled #dddddd 0.87.
        QVERIFY2(darkest < 0.5, qPrintable(QStringLiteral("the heading's darkest pixel has "
                                                          "lightness %1: drawn as disabled text")
                                               .arg(darkest)));
    }

    /*! Opened for conduits whose codes differ (-1), nothing is chosen: no tile is current, the
     *  details say why, and OK waits for a tile, so a Mixed field is never written by default. */
    void mixedOpensWithNothingChosen()
    {
        CulvertCodeDialog dialog(-1);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QListView *view = paletteOf(dialog);
        auto *buttons = dialog.findChild<QDialogButtonBox *>();
        QVERIFY(view && buttons && buttons->button(QDialogButtonBox::Ok));
        QCOMPARE(dialog.selectedCode(), -1);
        QVERIFY(!view->currentIndex().isValid());
        QVERIFY2(detailsText(dialog).contains(QStringLiteral("different")),
                 qPrintable(detailsText(dialog)));
        QVERIFY(!buttons->button(QDialogButtonBox::Ok)->isEnabled());
        view->setCurrentIndex(indexOf(view, 0));
        QCOMPARE(dialog.selectedCode(), 0);
        QVERIFY(buttons->button(QDialogButtonBox::Ok)->isEnabled());
    }

    /*! At its opening size the palette is three tiles wide and every tile and heading shows its
     *  whole label (wrapped, never cut); the preview has room for its three views. */
    void opensAtAUsableSizeWithWholeLabels()
    {
        CulvertCodeDialog dialog(1);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QTest::qWait(300);
        QListView *view = paletteOf(dialog);
        const QAbstractItemModel *model = view->model();
        const QFontMetrics plain(view->font());
        QFont bold = view->font();
        bold.setBold(true);
        const QFontMetrics heavy(bold);
        int tilesInFirstRow = 0;
        int firstRowTop = -1;
        for (int row = 0; row < model->rowCount(); ++row) {
            const QModelIndex index = model->index(row, 0);
            view->scrollTo(index);
            const QRect r = view->visualRect(index);
            const bool heading = index.data(CulvertCodeDialog::HeadingRole).toBool();
            const QString text = index.data().toString();
            const QFontMetrics &fm = heading ? heavy : plain;
            const int needed =
                fm.boundingRect(QRect(0, 0, r.width() - 16, 10000), Qt::TextWordWrap, text)
                    .height();
            const int icon = heading ? 0 : view->iconSize().height();
            QVERIFY2(r.height() >= icon + needed, qPrintable(text));
            QVERIFY2(r.right() < view->viewport()->width(), qPrintable(text));
            if (!heading && index.data(CulvertCodeDialog::CodeRole).toInt() > 0) {
                if (firstRowTop < 0)
                    firstRowTop = r.top();
                if (r.top() == firstRowTop)
                    ++tilesInFirstRow;
            }
        }
        QVERIFY2(tilesInFirstRow >= 3, qPrintable(QString::number(tilesInFirstRow)));
        const QWidget *preview = dialog.findChild<QWidget *>(QStringLiteral("culvertCodePreview"));
        QVERIFY(preview);
        QVERIFY(preview->width() >= 380 && preview->height() >= 420);
    }

    /*! The preview draws the chosen code. */
    void previewFollowsTheChoice()
    {
        CulvertCodeDialog dialog(1);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QWidget *preview = dialog.findChild<QWidget *>(QStringLiteral("culvertCodePreview"));
        QVERIFY(preview);
        const QImage before = preview->grab().toImage();
        QListView *view = paletteOf(dialog);
        view->setCurrentIndex(indexOf(view, 17));
        const QImage after = preview->grab().toImage();
        QVERIFY(before != after);
    }

    /*! Review images (only with SWMMVIS_CULVERT_DIALOG_OUTPUT). */
    void writeReviewImages()
    {
        if (outputDir().isEmpty())
            QSKIP("SWMMVIS_CULVERT_DIALOG_OUTPUT not set");
        QVERIFY(QDir().mkpath(outputDir()));
        struct Shot {
            const char *name;
            int code;
            int shape;
        };
        for (const Shot &shot : {Shot{"circular-code-9", 9, SWMM_XSECT_CIRCULAR},
                                 Shot{"box-code-17", 17, SWMM_XSECT_RECT_CLOSED},
                                 Shot{"arch-code-46", 46, SWMM_XSECT_ARCH}, Shot{"none", 0, -1}}) {
            CulvertConduit conduit;
            conduit.xsectShape = shot.shape;
            conduit.rise = QStringLiteral("D 3.00 ft");
            conduit.span = QStringLiteral("B 5.00 ft");
            CulvertCodeDialog dialog(shot.code, conduit);
            dialog.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dialog));
            QTest::qWait(400);
            QVERIFY(dialog.grab().save(
                QDir(outputDir()).filePath(QString::fromLatin1(shot.name) + ".png")));
        }
    }
};

QTEST_MAIN(TestCulvertCodeDialog)
#include "test_culvertcodedialog.moc"
