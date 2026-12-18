// F3 viewer: modes, large files, search, navigation (run offscreen).

#include "TestLaunchGuard.h"
#include "ui/Theme.h"
#include "ui/viewer/ByteViews.h"
#include "ui/viewer/ImageView.h"
#include "ui/viewer/MediaControls.h"
#include "ui/viewer/ViewerWindow.h"
#include "ui/viewer/OfficeDocument.h"

#include <QCheckBox>
#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QDirIterator>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QTextBrowser>
#include <QTreeWidget>
#include "core/FileOps.h"
#include "core/Archive.h"
#include "core/Search.h"
#include "ui/viewer/PresentationView.h"
#include "core/OfficeArchive.h"
#include "core/OfficeInput.h"
#include <QScopeGuard>
#include <QTableView>
#include <QScrollBar>
#include <QTabBar>
#include <QImage>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSignalSpy>
#include <QTextBlock>
#include <QTextTable>
#include <QTextList>
#include <QTextLayout>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <sys/stat.h>

using namespace tandem;

class TestViewer : public QObject {
    Q_OBJECT

    QTemporaryDir m_tmp;
    QString P(const QString& n) const { return m_tmp.filePath(n); }

    static void writeFile(const QString& path, const QByteArray& data)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(data);
    }

    // Opens a viewer and waits for the first load to finish.
    std::unique_ptr<ViewerWindow> open(const QStringList& files, int index = 0)
    {
        auto w = std::make_unique<ViewerWindow>(files, index);
        w->setAttribute(Qt::WA_DeleteOnClose, false);
        QSignalSpy spy(w.get(), &ViewerWindow::loaded);
        w->show();
        if (spy.isEmpty())
            spy.wait(5000);
        w->activateWindow();
        (void)QTest::qWaitForWindowActive(w.get());
        return w;
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        installTestLaunchGuard();  // never real apps
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_tmp.filePath("config")));
        applyTheme(*qApp);

        writeFile(P("hello.cpp"), "int main()\n{\n    return 0; // hi\n}\n");
        writeFile(P("blob.bin"), QByteArray("\x7f" "ELF\0\0\0\1binary", 14) + QByteArray(1000, '\0'));
        QImage img(64, 32, QImage::Format_RGB32);
        img.fill(Qt::blue);
        QVERIFY(img.save(P("pic.png")));

        // ~3 MB of numbered lines with a unique marker near the end.
        QByteArray big;
        for (int i = 0; i < 60000; ++i)
            big += "line " + QByteArray::number(i) + " lorem ipsum dolor sit amet consectetur\n";
        big += "the NEEDLE-XYZ marker\n";
        for (int i = 0; i < 100; ++i)
            big += "tail " + QByteArray::number(i) + "\n";
        writeFile(P("big.log"), big);
    }

    // The preview column can be narrow: its switch and "Wrap lines" go
    // under the title and the status line instead of holding it wide.
    void embeddedPreviewFolds()
    {
        QWidget host;
        host.resize(500, 520);
        ViewerWindow w({P("hello.cpp")}, 0, &host, true);
        QSignalSpy spy(&w, &ViewerWindow::loaded);
        w.setGeometry(0, 0, 420, 500);
        host.show();
        if (spy.isEmpty())
            spy.wait(3000);
        auto* segment = w.findChild<QWidget*>(QStringLiteral("segment"));
        auto* wrap = w.findChild<QCheckBox*>();
        QVERIFY(segment && wrap);
        w.setShowInfo(false);
        const auto none = [](QWidget*) {};
        w.setActions({{QString(), QStringLiteral("Send to phone ▾"), none},
                      {QString(), QStringLiteral("Upload to filebin ▾"), none}});
        QTRY_VERIFY(segment->isVisible() && wrap->isVisible());
        QTRY_COMPARE(segment->mapTo(&w, QPoint()).y(), 8);  // beside the title
        const int wideWrapY = wrap->mapTo(&w, QPoint()).y();
        if (qEnvironmentVariableIsSet("TANDEM_SHOTS")) {
            QTest::qWait(300);  // settled
            w.grab().save(qEnvironmentVariable("TANDEM_SHOTS") + QStringLiteral("/wide.png"));
        }

        QVERIFY(w.minimumSizeHint().width() <= 200);
        host.resize(500, 820);
        w.setGeometry(0, 0, 190, 800);
        QTRY_VERIFY(segment->mapTo(&w, QPoint()).y() > 30);  // under it
        QVERIFY(wrap->mapTo(&w, QPoint()).y() > wideWrapY);
        QVERIFY(segment->geometry().right() < w.width());
        // The actions wrap onto more lines rather than running off the side.
        auto button = [&w](const QString& label) -> QWidget* {
            for (auto* b : w.findChildren<QAbstractButton*>())
                if (b->isVisible() && b->accessibleName().contains(label))
                    return b;
            return nullptr;
        };
        QWidget* send = button(QStringLiteral("Send to phone"));
        QWidget* upload = button(QStringLiteral("Upload to filebin"));
        QVERIFY(send && upload);
        QVERIFY(upload->mapTo(&w, QPoint()).y() > send->mapTo(&w, QPoint()).y());
        QVERIFY(upload->mapTo(&w, QPoint(upload->width(), 0)).x() <= w.width());
        QTRY_VERIFY(segment->geometry().bottom() < segment->parentWidget()->height());  // the bar grew for it
        if (qEnvironmentVariableIsSet("TANDEM_SHOTS")) {
            QTest::qWait(300);  // settled
            w.grab().save(qEnvironmentVariable("TANDEM_SHOTS") + QStringLiteral("/narrow.png"));
        }
    }

    void smallTextIsHighlighted()
    {
        auto w = open({P("hello.cpp")});
        QCOMPARE(w->mode(), ViewerWindow::Mode::Text);
        QVERIFY(!w->usesLargeTextView());
        QVERIFY(w->textEdit()->toPlainText().contains("return 0;"));
#ifdef TANDEM_TEST_HIGHLIGHTING
        // KSyntaxHighlighting is optional on every platform.
        QVERIFY(!w->textEdit()->document()->firstBlock().layout()->formats().isEmpty());
#else
        QVERIFY(w->textEdit()->document()->firstBlock().layout()->formats().isEmpty());
#endif
    }

    void binaryOpensAsHex()
    {
        auto w = open({P("blob.bin")});
        QCOMPARE(w->mode(), ViewerWindow::Mode::Hex);
        QTest::keyClick(w.get(), Qt::Key_1);  // force text mode
        QTRY_COMPARE(w->mode(), ViewerWindow::Mode::Text);
    }

    void imageOpensAsImage()
    {
        auto w = open({P("pic.png")});
        QCOMPARE(w->mode(), ViewerWindow::Mode::Image);
        QCOMPARE(w->imageView()->image().size(), QSize(64, 32));
        QTest::keyClick(w.get(), Qt::Key_3);
        QCOMPARE(w->mode(), ViewerWindow::Mode::Hex);
    }

    // Types the image plugins name differently still open as images:
    // APNG is a PNG subtype the PNG plugin reads.
    void imageSubtypesOpenAsImage()
    {
        QFile::remove(P("pic.apng"));
        QVERIFY(QFile::copy(P("pic.png"), P("pic.apng")));
        auto w = open({P("pic.apng")});
        QCOMPARE(w->mode(), ViewerWindow::Mode::Image);
        QCOMPARE(w->imageView()->image().size(), QSize(64, 32));
    }

    void largeTextScrollsAndSearches()
    {
        auto w = open({P("big.log")});
        QCOMPARE(w->mode(), ViewerWindow::Mode::Text);
        QVERIFY(w->usesLargeTextView());
        TextScrollView* v = w->largeTextView();
        QCOMPARE(v->topOffset(), qint64(0));

        QTest::keyClick(v, Qt::Key_Down);
        QTRY_COMPARE(v->topOffset(), qint64(QByteArray("line 0 lorem ipsum dolor sit amet consectetur\n").size()));
        QTest::keyClick(v, Qt::Key_Up);
        QTRY_COMPARE(v->topOffset(), qint64(0));

        QTest::keyClick(v, Qt::Key_End);
        QTRY_VERIFY(v->topOffset() > QFileInfo(P("big.log")).size() - 2000);

        QFile bigFile(P("big.log"));
        QVERIFY(bigFile.open(QIODevice::ReadOnly));
        const QByteArray all = bigFile.readAll();
        const qint64 needleAt = all.indexOf("NEEDLE-XYZ");
        QTest::keyClick(v, Qt::Key_Home);
        QTRY_COMPARE(v->topOffset(), qint64(0));
        QSignalSpy found(w.get(), &ViewerWindow::searchFinished);
        QTest::keyClick(w.get(), Qt::Key_F7);
        auto* edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(edit);
        QTest::keyClicks(edit, "needle-xyz");  // case-insensitive
        QTest::keyClick(edit, Qt::Key_Return);
        QVERIFY(found.wait(5000));
        QCOMPARE(found.first().first().toBool(), true);
        // The match line is on screen: top is a little before it.
        QTRY_VERIFY(v->topOffset() <= needleAt && v->topOffset() > needleAt - 4000);
    }

    void hexSearch()
    {
        auto w = open({P("blob.bin")});
        QSignalSpy found(w.get(), &ViewerWindow::searchFinished);
        QTest::keyClick(w.get(), Qt::Key_F7);
        QTest::keyClicks(QApplication::focusWidget(), "binary");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QVERIFY(found.wait(5000));
        QVERIFY(found.first().first().toBool());
    }

    void nextAndPreviousFile()
    {
        auto w = open({P("hello.cpp"), P("pic.png"), P("big.log")});
        QSignalSpy spy(w.get(), &ViewerWindow::loaded);
        QTest::keyClick(w->textEdit(), Qt::Key_N);  // works with the text widget focused
        QTRY_COMPARE(w->currentPath(), P("pic.png"));
        QTRY_COMPARE(w->mode(), ViewerWindow::Mode::Image);
        QTest::keyClick(w.get(), Qt::Key_P);
        QTRY_COMPARE(w->currentPath(), P("hello.cpp"));
    }

    void fifoDoesNotHang()
    {
        QVERIFY(::mkfifo(QFile::encodeName(P("pipe")).constData(), 0600) == 0);
        auto w = open({P("pipe")});
        QTRY_VERIFY(!w->isLoading());
    }

    void jsonIsPrettyPrinted()
    {
        writeFile(P("min.json"), R"({"name":"tandem","tags":["fast","files"],"n":3})");
        auto w = open({P("min.json")});
        QCOMPARE(w->kind(), PreviewKind::Json);
        QCOMPARE(w->mode(), ViewerWindow::Mode::Text);
        QTRY_VERIFY(w->textEdit()->toPlainText().contains("\n    \"tags\": ["));
    }

    void markdownIsRendered()
    {
        writeFile(P("notes.md"), "# Title\n\nSome *emphasis* and a list:\n\n- one\n- two\n");
        auto w = open({P("notes.md")});
        QCOMPARE(w->kind(), PreviewKind::Markdown);
        QCOMPARE(w->mode(), ViewerWindow::Mode::Image);
        QTRY_VERIFY(w->documentView()->toPlainText().startsWith("Title"));
        QTest::keyClick(w.get(), Qt::Key_1);  // the source is still there
        QTRY_VERIFY(w->textEdit()->toPlainText().startsWith("# Title"));
    }

    void powerPointLayout()
    {
        const auto root = P("layout/ppt");
        for (const auto& dir : {"/_rels", "/slides/_rels", "/slideLayouts/_rels", "/slideMasters"})
            QVERIFY(QDir().mkpath(root + dir));
        writeFile(root + "/presentation.xml", "<presentation xmlns:r='urn:rel'><sldId r:id='a'/></presentation>");
        writeFile(root + "/_rels/presentation.xml.rels", "<Relationships>"
                  "<Relationship Id='a' Target='slides/s.xml'/></Relationships>");
        writeFile(root + "/slides/s.xml", "<sld><sp><ph type='sldNum' idx='12'/><p><fld><t>1</t></fld></p></sp>"
                  "<graphicFrame><xfrm><off x='100' y='200'/><ext cx='600' cy='300'/></xfrm>"
                  "<tbl><tblGrid><gridCol w='400'/><gridCol w='200'/></tblGrid>"
                  "<tr h='200'><tc/><tc><p><t>Count</t></p></tc></tr>"
                  "<tr h='100'><tc><p><t>Total</t></p></tc><tc><p><t>42</t></p></tc></tr></tbl></graphicFrame>"
                  "<sp><ph type='sldNum'/><xfrm><off x='10' y='20'/><ext cx='30' cy='40'/></xfrm>"
                  "<p><t>1</t></p></sp><graphicFrame><tbl><tblGrid><gridCol w='1'/><gridCol w='1'/></tblGrid>"
                  "<tr h='1'><tc gridSpan='2'><p><t>Heading</t></p></tc><tc hMerge='1'/></tr>"
                  "</tbl></graphicFrame></sld>");
        writeFile(root + "/slides/_rels/s.xml.rels", "<Relationships><Relationship Id='l' "
                  "Type='urn:rel/slideLayout' Target='../slideLayouts/l.xml'/></Relationships>");
        writeFile(root + "/slideLayouts/l.xml", "<sldLayout><sp><ph type='sldNum' idx='12'/></sp></sldLayout>");
        writeFile(root + "/slideLayouts/_rels/l.xml.rels", "<Relationships><Relationship Id='m' "
                  "Type='urn:rel/slideMaster' Target='../slideMasters/m.xml'/></Relationships>");
        writeFile(root + "/slideMasters/m.xml", "<sldMaster><sp><ph type='sldNum' idx='4'/>"
                  "<xfrm><off x='8500000' y='6200000'/><ext cx='300000' cy='200000'/></xfrm></sp></sldMaster>");
        const auto path = P("layout.pptx");
        PackJob pack({root}, path + ".zip");
        QSignalSpy done(&pack, &Job::finished);
        pack.start();
        QVERIFY(done.wait(5000));
        QVERIFY(QFile::rename(path + ".zip", path));
        const auto result = presentationPreview(path);
        QVERIFY2(result.presentation, qPrintable(result.error));
        const auto& slide = result.presentation->slides.first();
        QCOMPARE(slide.size(), 4);
        QCOMPARE(slide[0].bounds, QRectF(8500000, 6200000, 300000, 200000));
        QCOMPARE(slide[2].bounds, QRectF(10, 20, 30, 40));
        QVERIFY(slide[1].text.isEmpty());
        const auto& cells = slide[1].cells;
        QCOMPARE(cells.size(), 4);
        QVERIFY(cells[0].text.isEmpty());
        QCOMPARE(cells[1].text, "Count");
        QCOMPARE(cells[1].bounds, QRectF(2. / 3, 0, 1. / 3, 2. / 3));
        QCOMPARE(cells[2].text, "Total");
        QCOMPARE(cells[3].text, "42");
        QCOMPARE(cells[3].bounds, QRectF(2. / 3, 2. / 3, 1. / 3, 1. / 3));
        QCOMPARE(slide[3].cells.size(), 1);
        QCOMPARE(slide[3].cells.first().bounds, QRectF(0, 0, 1, 1));
        QCOMPARE(slide[3].cells.first().text, "Heading");
    }

    void lateSlidePictures()
    {
        const auto root = P("plots/ppt");
        for (const auto& dir : {"/_rels", "/slides/_rels", "/media", "/slideLayouts/_rels", "/slideMasters/_rels"})
            QVERIFY(QDir().mkpath(root + dir));
        writeFile(root + "/presentation.xml", "<presentation xmlns:r='urn:rel'>"
                  "<sldId r:id='a'/><sldId r:id='b'/></presentation>");
        writeFile(root + "/_rels/presentation.xml.rels", "<Relationships>"
                  "<Relationship Id='a' Target='slides/a.xml'/><Relationship Id='b' Target='slides/b.xml'/>"
                  "</Relationships>");
        // Six large images leave too little room for the next slide in a deck-wide pixel budget.
        QImage plot(800, 800, QImage::Format_RGB32);
        QByteArray first, links;
        for (int i = 0; i < 7; ++i) {
            plot.fill(i == 6 ? Qt::blue : Qt::red);
            const auto id = QByteArray::number(i);
            QVERIFY(plot.save(root + "/media/" + QString::number(i) + ".png"));
            if (i < 6)
                first += "<pic><blip embed='" + id + "'/></pic>";
            links += "<Relationship Id='" + id + "' Target='../media/" + id + ".png'/>";
        }
        writeFile(root + "/slideLayouts/l.xml", "<sldLayout/>");
        writeFile(root + "/slideLayouts/_rels/l.xml.rels", "<Relationships><Relationship Id='m' "
                  "Type='urn:rel/slideMaster' Target='../slideMasters/m.xml'/></Relationships>");
        writeFile(root + "/slideMasters/m.xml", "<sldMaster><bg><blip embed='paper'/></bg>"
                  "<pic><blip embed='logo'/><srcRect t='25000'/><xfrm flipV='1'><off x='0' y='0'/>"
                  "<ext cx='1500000' cy='1200000'/></xfrm></pic></sldMaster>");
        writeFile(root + "/slideMasters/_rels/m.xml.rels", "<Relationships>"
                  "<Relationship Id='paper' Target='../media/0.png'/>"
                  "<Relationship Id='logo' Target='../media/6.png'/></Relationships>");
        links += "<Relationship Id='l' Type='urn:rel/slideLayout' Target='../slideLayouts/l.xml'/>";
        writeFile(root + "/slides/a.xml", "<sld showMasterSp='0'><bg><blip embed='6'/></bg>" + first + "</sld>");
        writeFile(root + "/slides/b.xml", "<sld><pic><blip embed='6'/></pic></sld>");
        for (const auto& name : {"/slides/_rels/a.xml.rels", "/slides/_rels/b.xml.rels"})
            writeFile(root + name, "<Relationships>" + links + "</Relationships>");
        const auto path = P("plots.pptx");
        PackJob pack({root}, path + ".zip");
        QSignalSpy done(&pack, &Job::finished);
        pack.start();
        QVERIFY(done.wait(5000));
        QVERIFY(QFile::rename(path + ".zip", path));
        const auto result = presentationPreview(path);
        QVERIFY(result.presentation);
        QCOMPARE(result.presentation->slides.size(), 2);
        const auto& firstSlide = result.presentation->slides.first();
        QCOMPARE(firstSlide.size(), 7);
        QCOMPARE(firstSlide.first().picturePath, "ppt/media/6.png");
        const auto& last = result.presentation->slides.last();
        QCOMPARE(last.size(), 3);
        QCOMPARE(last[0].picturePath, "ppt/media/0.png");
        QCOMPARE(last[0].bounds.size(), result.presentation->size);
        QCOMPARE(last[1].source, QRectF(0, .25, 1, .75));
        QVERIFY(last[1].flipY);
        QCOMPARE(last[2].picturePath, "ppt/media/6.png");
        PresentationView view(nullptr);
        view.resize(640, 480);
        view.showPreview(result.presentation);
        view.show();
        QTRY_COMPARE(view.grab().toImage().pixelColor(view.rect().center()), QColor(Qt::red));
        QTest::keyClick(&view, Qt::Key_End);
        QTRY_COMPARE(view.grab().toImage().pixelColor(view.rect().center()), QColor(Qt::blue));
        QCOMPARE(view.grab().toImage().pixelColor(60, 220), QColor(Qt::red));
    }

    void presentations()
    {
        QVERIFY(QDir().mkpath(P("ppt/_rels")));
        QVERIFY(QDir().mkpath(P("ppt/slides/_rels")));
        QVERIFY(QDir().mkpath(P("ppt/media")));
        QVERIFY(QDir().mkpath(P("Pictures")));
        QVERIFY(QFile::copy(P("pic.png"), P("ppt/media/image.png")));
        QVERIFY(QFile::copy(P("pic.png"), P("Pictures/slide.png")));
        writeFile(P("ppt/presentation.xml"), "<presentation xmlns:r='urn:rel'><sldIdLst>"
                  "<sldId id='256' r:id='a'/><sldId id='257' r:id='b'/></sldIdLst></presentation>");
        writeFile(P("ppt/_rels/presentation.xml.rels"), "<Relationships>"
                  "<Relationship Id='a' Target='slides/slide2.xml'/>"
                  "<Relationship Id='b' Target='slides/slide1.xml'/></Relationships>");
        // The second title blends into the paper. Recolouring both makes them overlap.
        const QByteArray title = "<sp><ph type='title'/><xfrm><off x='100' y='100'/>"
                                 "<ext cx='8500000' cy='572700'/></xfrm><p><r><rPr><solidFill>";
        writeFile(P("ppt/slides/slide2.xml"), "<sld>" + title +
                  "<srgbClr val='304FFE'/></solidFill></rPr><t>Spring</t></r><r><t> report</t></r></p></sp>" +
                  title + "<srgbClr val='FAFAFA'/></solidFill></rPr><t>Old title</t></r></p></sp></sld>");
        writeFile(P("ppt/slides/slide1.xml"), "<sld><pic><blip embed='image'/><xfrm><off x='0' y='0'/>"
                  "<ext cx='9144000' cy='6858000'/></xfrm></pic></sld>");
        writeFile(P("ppt/slides/_rels/slide1.xml.rels"), "<Relationships>"
                  "<Relationship Id='image' Target='../media/image.png'/></Relationships>");
        writeFile(P("content.xml"), "<presentation><page master-page-name='main'><frame class='title'><p>Spring <span>report</span></p>"
                  "</frame></page><page><frame width='10in' height='7.5in'><image href='Pictures/slide.png'/>"
                  "</frame></page></presentation>");
        writeFile(P("styles.xml"), "<styles><page-layout name='slide'><page-layout-properties page-width='10in' "
                  "page-height='7.5in'/></page-layout><page-layout name='notes'><page-layout-properties "
                  "page-width='8in' page-height='11in'/></page-layout><master-page name='main' page-layout-name='slide'/>"
                  "<master-page name='other' page-layout-name='notes'/></styles>");
        for (bool powerPoint : {true, false}) {
            const QString path = P(powerPoint ? "slides.PptX" : "slides.odp");
            const QStringList sources = powerPoint ? QStringList{P("ppt")} :
                QStringList{P("content.xml"), P("styles.xml"), P("Pictures")};
            PackJob pack(sources, path + ".zip");
            QSignalSpy done(&pack, &Job::finished);
            pack.start();
            QVERIFY(done.wait(5000));
            QVERIFY(QFile::rename(path + ".zip", path));
            auto result = presentationPreview(path);
            QVERIFY2(result.presentation, qPrintable(result.error));
            if (!powerPoint)
                QCOMPARE(result.presentation->size, QSizeF(720, 540));
            const auto& slides = result.presentation->slides;
            QCOMPARE(slides.size(), 2);
            const auto first = result.presentation->visibleSlide(0, Qt::white);
            QCOMPARE(first.size(), 1);
            QCOMPARE(first.first().text, "Spring report");
            QVERIFY(first.first().title);
            if (powerPoint) {
                QCOMPARE(slides[0].size(), 2);
                const auto dark = result.presentation->visibleSlide(0, Qt::black);
                QCOMPARE(dark.size(), 1);
                QCOMPARE(dark.first().text, "Old title");
            }
            QCOMPARE(slides[1].size(), 1);
            const auto image = result.presentation->pictures.value(slides[1].first().picturePath);
            QCOMPARE(QImage::fromData(image).size(), QSize(64, 32));
            auto w = open({path});
            QCOMPARE(w->kind(), PreviewKind::Presentation);
            auto* tabs = w->findChild<QTabBar*>();
            QVERIFY(tabs);
            QCOMPARE(tabs->count(), 2);
            auto* page = tabs->parentWidget();
            QTest::keyClick(page, Qt::Key_Right);
            QCOMPARE(tabs->currentIndex(), 1);
            QTRY_COMPARE(page->grab().toImage().pixelColor(page->rect().center()), QColor(Qt::blue));
            // The blue picture is letterboxed inside the slide.
            const QPoint paper(page->width() / 2, tabs->y() / 10);
            QCOMPARE(page->grab().toImage().pixelColor(paper), theme().imageBackground);
            QTest::keyClick(page, Qt::Key_Home);
            QCOMPARE(tabs->currentIndex(), 0);
            QStringList hits;
            QVERIFY(runSearch({m_tmp.path(), "spring report", true}, nullptr, 100,
                              [&](const QStringList& batch) { hits += batch; }).isEmpty());
            QVERIFY(hits.contains(QFileInfo(path).fileName()));
            QWidget host;
            ViewerWindow preview({path}, 0, &host, true);
            host.show();
            QTRY_VERIFY(preview.findChild<QTabBar*>());
            QCOMPARE(preview.findChild<QTabBar*>()->count(), 2);
        }
    }

    void spreadsheets()
    {
        QVERIFY(QDir().mkpath(P("xl/_rels")));
        QVERIFY(QDir().mkpath(P("xl/worksheets")));
        writeFile(P("xl/workbook.xml"), "<workbook><sheet name='Data' id='a'/><sheet name='More' id='b'/></workbook>");
        writeFile(P("xl/_rels/workbook.xml.rels"),
                  "<Relationships><Relationship Id='a' Target='worksheets/other.xml'/>"
                  "<Relationship Id='b' Target='/xl/worksheets/next.xml'/></Relationships>");
        writeFile(P("xl/sharedStrings.xml"), "<sst><si><r><t>Spring</t></r><r><t> sales</t></r></si>"
                  "<si><t>Unused</t></si></sst>");
        writeFile(P("xl/styles.xml"), "<styleSheet><numFmts><numFmt numFmtId='164' formatCode='yyyy-mm-dd'/>"
                  "</numFmts><cellXfs><xf/><xf numFmtId='9'/><xf numFmtId='164'/></cellXfs></styleSheet>");
        writeFile(P("xl/worksheets/other.xml"), "<worksheet><sheetFormatPr defaultColWidth='12.75'/>"
                  "<cols><col min='1' max='2' width='6.375'/><col min='3' max='3' width='22.5'/>"
                  "<col min='4' max='4' style='2'/><col min='6' max='6' hidden='1'/></cols>"
                  "<row r='2'><c r='C2' t='s'><v>0</v></c>"
                  "<c s='1'><f>HiddenFormula</f><v>0.42</v></c><c s='2'><v>45292</v></c>"
                  "<c r='G2'><v>7</v></c></row></worksheet>");
        writeFile(P("xl/worksheets/next.xml"), "<worksheet><sheetFormatPr baseColWidth='11'/>"
                  "<row><c t='inlineStr'><is><t>Autumn</t></is></c>"
                  "<c t='inlineStr'><is><t>Autumn forecast</t></is></c></row></worksheet>");
        writeFile(P("content.xml"), "<spreadsheet><table name='Data'><table-row/><table-row>"
                  "<table-cell number-columns-repeated='2'/><table-cell><p>Spring <span>sales</span></p></table-cell>"
                  "<table-cell formula='HiddenFormula'><p>42%</p></table-cell></table-row></table>"
                  "<table name='More'><table-row><table-cell number-columns-repeated='3'><p>Autumn</p></table-cell>"
                  "</table-row></table></spreadsheet>");
        for (bool excel : {true, false}) {
            const QString path = P(excel ? "book.XlsX" : "book.ods");
            PackJob pack({P(excel ? "xl" : "content.xml")}, path + ".zip");
            QSignalSpy done(&pack, &Job::finished);
            pack.start();
            QVERIFY(done.wait(5000));
            QVERIFY(QFile::rename(path + ".zip", path));
            auto w = open({path});
            QCOMPARE(w->kind(), PreviewKind::Spreadsheet);
            auto* grid = w->findChild<QTableView*>();
            auto* tabs = w->findChild<QTabBar*>();
            QVERIFY(grid && tabs);
            QCOMPARE(tabs->count(), 2);
            QCOMPARE(tabs->tabText(0), "Data");
            const auto paper = grid->viewport()->grab().toImage();
            QCOMPARE(paper.pixelColor(4, grid->rowHeight(0) + 4), theme().imageBackground);
            QVERIFY(qAbs(grid->palette().text().color().lightness() - theme().imageBackground.lightness()) > 100);
            int digit = 0;
            for (auto ch : QStringLiteral("0123456789"))
                digit = qMax(digit, grid->fontMetrics().horizontalAdvance(ch));
            if (excel) {
                QCOMPARE(grid->columnWidth(0), qRound(6.375 * digit));
                QCOMPARE(grid->columnWidth(1), grid->columnWidth(0));
                QCOMPARE(grid->columnWidth(2), qRound(22.5 * digit));
                QCOMPARE(grid->columnWidth(3), qRound(12.75 * digit));
                QVERIFY(grid->isColumnHidden(5));
                QCOMPARE(grid->columnWidth(6), grid->columnWidth(3));
            }
            QCOMPARE(grid->model()->index(1, 2).data().toString(), "Spring sales");
            QCOMPARE(grid->model()->index(1, 3).data().toString(), "42%");
            if (excel)
                QCOMPARE(grid->model()->index(1, 4).data().toString(), "2024-01-01");
            grid->setFocus();
            QTest::keyClick(grid, Qt::Key_Tab);
            QVERIFY(tabs->hasFocus());
            QTest::keyClick(tabs, Qt::Key_Right);
            if (excel) {
                QCOMPARE(grid->columnWidth(0), 11 * digit + 5);
                QVERIFY(grid->columnWidth(1) >= grid->fontMetrics().horizontalAdvance("Autumn forecast"));
            }
            QCOMPARE(grid->model()->index(0, excel ? 0 : 2).data().toString(), "Autumn");
            QStringList hits;
            QVERIFY(runSearch({m_tmp.path(), "spring sales", true}, nullptr, 100,
                              [&](const QStringList& batch) { hits += batch; }).isEmpty());
            QVERIFY(hits.contains(QFileInfo(path).fileName()));
            QWidget host;
            ViewerWindow preview({path}, 0, &host, true);
            host.show();
            QTRY_VERIFY(preview.findChild<QTableView*>());
            QCOMPARE(preview.findChild<QTableView*>()->model()->index(1, 2).data().toString(), "Spring sales");
            QVERIFY(officeContains(path, "Autumn", Qt::CaseSensitive, nullptr));
            QVERIFY(!officeContains(path, "Unused", Qt::CaseSensitive, nullptr));
            QVERIFY(!officeContains(path, "HiddenFormula", Qt::CaseSensitive, nullptr));
        }
    }

    void spreadsheetTextOverflow()
    {
        QVERIFY(QDir().mkpath(P("flow/xl/_rels")));
        QVERIFY(QDir().mkpath(P("flow/xl/worksheets")));
        writeFile(P("flow/xl/workbook.xml"), "<workbook><sheet name='Notes' id='a'/><sheet name='Data' id='b'/></workbook>");
        writeFile(P("flow/xl/_rels/workbook.xml.rels"),
                  "<Relationships><Relationship Id='a' Target='worksheets/notes.xml'/>"
                  "<Relationship Id='b' Target='worksheets/data.xml'/></Relationships>");
        const QByteArray label = QByteArray("Read these instructions carefully. ").repeated(5);
        writeFile(P("flow/xl/worksheets/notes.xml"),
                  "<worksheet><sheetFormatPr defaultColWidth='11.44'/><cols><col min='1' max='1' width='12.67'/>"
                  "<col min='2' max='16384' width='11.44'/></cols><row><c t='inlineStr'><is><t>" + label +
                  "</t></is></c></row></worksheet>");
        writeFile(P("flow/xl/worksheets/data.xml"),
                  "<worksheet><cols><col min='1' max='1' width='16'/><col min='2' max='4' width='10'/></cols>"
                  "<row><c t='inlineStr'><is><t>" + label + "</t></is></c><c r='C1'><v>1</v></c>"
                  "<c r='D1'><v>2</v></c></row><row><c r='C2'><v>1</v></c><c r='D2'><v>2</v></c></row></worksheet>");
        PackJob pack({P("flow/xl")}, P("flow.zip"));
        QSignalSpy done(&pack, &Job::finished);
        pack.start();
        QVERIFY(done.wait(5000));
        QVERIFY(QFile::rename(P("flow.zip"), P("flow.xlsx")));
        auto w = open({P("flow.xlsx")});
        w->resize(520, 400);
        auto* grid = w->findChild<QTableView*>();
        auto* tabs = w->findChild<QTabBar*>();
        QVERIFY(grid && tabs);
        grid->clearSelection();
        grid->clearFocus();
        const auto cell = [&](int row, int col) {
            const QRect rect = grid->visualRect(grid->model()->index(row, col)).adjusted(3, 2, -3, -2);
            return grid->viewport()->grab(rect).toImage();
        };
        const auto hasText = [](const QImage& image) {
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixelColor(x, y) != theme().imageBackground)
                        return true;
            return false;
        };
        int digit = 0;
        for (auto ch : QStringLiteral("0123456789"))
            digit = qMax(digit, grid->fontMetrics().horizontalAdvance(ch));
        QCOMPARE(grid->columnWidth(0), qRound(12.67 * digit));
        QVERIFY(grid->model()->columnCount() >= 4);
        QVERIFY(hasText(cell(0, 1)));
        grid->horizontalScrollBar()->setValue(grid->columnWidth(0) + grid->columnWidth(1));
        QVERIFY(grid->columnViewportPosition(0) < 0);
        QVERIFY(hasText(cell(0, 2)));
        tabs->setCurrentIndex(1);
        grid->clearSelection();
        grid->clearFocus();
        QCOMPARE(grid->columnWidth(0), 16 * digit);
        QVERIFY(hasText(cell(0, 1)));
        QVERIFY(!hasText(cell(1, 1)));
        QCOMPARE(cell(0, 2), cell(1, 2));
    }

    void legacyOffice()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto bin = tmp.filePath("bin");
        const auto root = tmp.filePath("files");
        QVERIFY(QDir().mkpath(bin));
        QVERIFY(QDir().mkpath(root));
        QVERIFY(QDir().mkpath(tmp.filePath("word")));
        const auto source = root + "/Annual report.DoC";
        writeFile(source, "original");
        writeFile(tmp.filePath("word/document.xml"),
                  "<document><body><p><r><t>Spring report</t></r></p></body></document>");
        PackJob pack({tmp.filePath("word")}, source + ".zip");
        QSignalSpy done(&pack, &Job::finished);
        pack.start();
        QVERIFY(done.wait(5000));

        QVERIFY(QFile::link(QStandardPaths::findExecutable("grep"), bin + "/grep"));
        QMap<QByteArray, QByteArray> saved;
        for (auto key : {"HOME", "PATH", "UV_TOOL_BIN_DIR", "PIPX_BIN_DIR", "XDG_BIN_HOME", "XDG_DATA_HOME"}) {
            saved.insert(key, qgetenv(key));
            qputenv(key, QFile::encodeName(tmp.path()));
        }
        auto restore = qScopeGuard([&] {
            for (auto it = saved.cbegin(); it != saved.cend(); ++it)
                if (it.value().isNull())
                    qunsetenv(it.key().constData());
                else
                    qputenv(it.key().constData(), it.value());
        });
        qputenv("PATH", QFile::encodeName(bin));
        qputenv("XDG_DATA_HOME", QFile::encodeName(tmp.filePath("share")));
        auto script = [&](const QString& name, const QByteArray& body) {
            writeFile(name, "#!/bin/sh\n" + body + "\n");
            QVERIFY(QFile::setPermissions(name, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        };
        script(bin + "/pip", "exit 0");
        script(bin + "/uv", "exit 1");
        QVERIFY(OfficeInput(source, OfficeArchive::Preview, nullptr).installCommand.isEmpty());
        script(bin + "/pipx", "test \"$*\" = --version");
        QCOMPARE(OfficeInput("book.XLS", OfficeArchive::Preview, nullptr).installCommand, "pipx install msxls2xlsx");
        script(bin + "/uv", "echo probe > probe; test \"$*\" = 'tool --help'");
        QVERIFY(!officeContains(source, "spring", Qt::CaseInsensitive, nullptr));
        QVERIFY(!QFile::exists(tmp.filePath("probe")));
        QCOMPARE(OfficeInput("slides.Ppt", OfficeArchive::Preview, nullptr).installCommand, "uv tool install ppt2pptx");

        QVERIFY(QFile::rename(bin + "/uv", tmp.filePath("uv")));
        QCOMPARE(OfficeInput(source, OfficeArchive::Preview, nullptr).installCommand,
                 "'" + tmp.filePath("uv") + "' tool install msdoc2docx");
        QVERIFY(QFile::rename(tmp.filePath("uv"), bin + "/uv"));
        auto w = open({source});
        auto* copy = w->findChild<QPushButton*>("copyInstallCommand");
        auto* retry = w->findChild<QPushButton*>("retryConversion");
        QVERIFY(copy && retry);
        QTRY_VERIFY(copy->isVisible() && retry->isVisible());
        copy->click();
        QCOMPARE(QGuiApplication::clipboard()->text(), "uv tool install msdoc2docx");

        // Simulate installing outside PATH while the viewer stays open.
        script(tmp.filePath("doc2docx"), "test \"$2\" = -o || exit 1\necho \"$3\" > \"$1.log\"\n/bin/cp \"$1.zip\" \"$3\"");
        retry->click();
        QTRY_VERIFY(w->documentView()->isVisible());
        QVERIFY(w->documentView()->toPlainText().contains("Spring report"));
        QVERIFY(!copy->isVisible() && !retry->isVisible());
        QFile log(source + ".log");
        QVERIFY(log.open(QIODevice::ReadOnly));
        const auto output = QString::fromUtf8(log.readAll().trimmed());
        QVERIFY(output.endsWith(".docx"));
        QVERIFY(!QFileInfo(output).dir().exists());
        QFile original(source);
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), "original");
        QStringList hits;
        QVERIFY(runSearch({root, "spring report", true}, nullptr, 100,
                          [&](const QStringList& batch) { hits += batch; }).isEmpty());
        QVERIFY(hits.contains("Annual report.DoC"));
        std::atomic<bool> cancelled{true};
        QVERIFY(OfficeInput(source, OfficeArchive::Preview, &cancelled).path.isEmpty());
    }

    void officeDocuments()
    {
        QVERIFY(QDir().mkpath(P("word/_rels")));
        QVERIFY(QDir().mkpath(P("word/media")));
        QVERIFY(QDir().mkpath(P("Pictures")));
        QVERIFY(QFile::copy(P("pic.png"), P("word/media/pic.png")));
        QVERIFY(QFile::copy(P("pic.png"), P("Pictures/pic.png")));
        writeFile(P("word/document.xml"),
                  "<w:document xmlns:w='urn:word' xmlns:a='urn:drawing' xmlns:r='urn:rel'><w:body>"
                  "<w:p><w:pPr><w:pStyle w:val='Heading1'/></w:pPr><w:r><w:t>Title</w:t></w:r></w:p>"
                  "<w:p><w:r><w:rPr><w:b/><w:i/><w:u w:val='single'/></w:rPr><w:t>&lt;test&gt;</w:t></w:r></w:p>"
                  "<w:p><w:pPr><w:numPr><w:numId w:val='1'/></w:numPr></w:pPr><w:r><w:t>Item</w:t></w:r></w:p>"
                  "<w:tbl><w:tblGrid><w:gridCol w:w='1200'/><w:gridCol w:w='2400'/></w:tblGrid>"
                  "<w:tr><w:tc><w:tcPr><w:gridSpan w:val='2'/></w:tcPr><w:p><w:r><w:t>Cell</w:t></w:r></w:p>"
                  "</w:tc></w:tr><w:tr><w:tc><w:p/></w:tc><w:tc><w:p/></w:tc></w:tr></w:tbl>"
                  "<w:p><w:r><a:positionH><a:align>right</a:align></a:positionH>"
                  "<a:blip r:embed='r1'/></w:r></w:p></w:body></w:document>");
        writeFile(P("word/_rels/document.xml.rels"),
                  "<Relationships><Relationship Id='r1' Target='media/pic.png'/></Relationships>");
        writeFile(P("content.xml"),
                  "<document xmlns:text='urn:text' xmlns:style='urn:style' xmlns:draw='urn:draw'>"
                  "<style:style style:name='T'><style:text-properties font-weight='bold' font-style='italic' "
                  "text-underline-style='solid'/></style:style>"
                  "<style:style style:name='Frame'><style:graphic-properties horizontal-pos='right'/></style:style>"
                  "<body><text>"
                  "<text:h text:outline-level='1'>Title</text:h>"
                  "<text:p><text:span text:style-name='T'>&lt;test&gt;</text:span></text:p>"
                  "<text:list><text:list-item><text:p>Item</text:p></text:list-item></text:list>"
                  "<table><table-row><table-cell><text:p>Cell</text:p></table-cell></table-row></table>"
                  "<text:p><draw:frame draw:style-name='Frame'><draw:image href='Pictures/pic.png'/></draw:frame>"
                  "<draw:image href='file:///missing.png'/></text:p>"
                  "</text></body></document>");
        for (const bool word : {true, false}) {
            const QString path = P(word ? "sample.DOCX" : "sample.odt");
            const QStringList sources = word ? QStringList{P("word")} : QStringList{P("content.xml"), P("Pictures")};
            PackJob pack(sources, path + ".zip");
            QSignalSpy done(&pack, &Job::finished);
            pack.start();
            QVERIFY(done.wait(5000));
            QVERIFY(QFile::rename(path + ".zip", path));
            auto w = open({path});
            QCOMPARE(w->kind(), PreviewKind::Document);
            QTRY_VERIFY(w->documentView()->isVisible());
            auto* view = w->documentView();
            QCOMPARE(view->viewport()->grab().toImage().pixelColor(4, 4), theme().imageBackground);
            QVERIFY(qAbs(view->palette().text().color().lightness() - theme().imageBackground.lightness()) > 100);
            QTextDocument* doc = view->document();
            QCOMPARE(doc->firstBlock().blockFormat().headingLevel(), 1);
            const auto format = doc->find("<test>").charFormat();
            QVERIFY(format.fontWeight() >= QFont::Bold);
            QVERIFY(format.fontItalic());
            QVERIFY(format.fontUnderline());
            QVERIFY(doc->find("Item").currentList());
            auto* table = doc->find("Cell").currentTable();
            QVERIFY(table);
            if (word) {
                QCOMPARE(table->columns(), 2);
                QCOMPARE(table->cellAt(0, 0).columnSpan(), 2);
                QCOMPARE(table->format().columnWidthConstraints().first().rawValue(), 100. / 3);
            }
            const QImage image = doc->resource(QTextDocument::ImageResource, QUrl("office:1")).value<QImage>();
            QCOMPARE(image.size(), QSize(64, 32));
            QCOMPARE(doc->toPlainText().count(QChar::ObjectReplacementCharacter), 1);
            QCOMPARE(doc->find(QString(QChar::ObjectReplacementCharacter)).blockFormat().alignment(), Qt::AlignRight);

            QWidget host;
            ViewerWindow panel({path}, 0, &host, true);
            panel.resize(420, 500);
            host.resize(panel.size());
            host.show();
            auto* embedded = panel.documentView();
            QTRY_VERIFY(embedded->isVisible());
            QCOMPARE(embedded->viewport()->grab().toImage().pixelColor(4, 4), theme().imageBackground);

            writeFile(P("after.md"), "# Markdown");
            panel.showFile(P("after.md"));
            QTRY_COMPARE(embedded->toPlainText(), QString("Markdown"));
            QVERIFY(!embedded->viewport()->autoFillBackground());
            QCOMPARE(embedded->palette().text().color(), theme().text);
        }
    }

    void officeLayout()
    {
        QVERIFY(QDir().mkpath(P("layout/word")));
        writeFile(P("layout/word/styles.xml"),
                  "<styles><style styleId='Child'><basedOn val='Base'/><pPr><jc val='center'/></pPr></style>"
                  "<style styleId='Base'><rPr><rFonts ascii='Liberation Serif'/><sz val='32'/><b/></rPr>"
                  "<pPr><spacing after='240' line='360'/><ind left='360' firstLine='120'/></pPr></style></styles>");
        writeFile(P("layout/word/document.xml"),
                  "<document><body><p><pPr><pStyle val='Child'/></pPr><r><t>Inherited </t></r>"
                  "<r><rPr><b val='0'/><color val='2266aa'/></rPr><t>Override</t></r></p>"
                  "<sectPr><pgSz w='10800' h='14400'/><pgMar left='900' right='720' top='600' bottom='480'/>"
                  "</sectPr></body></document>");
        writeFile(P("layout/styles.xml"),
                  "<styles><style name='Base'><text-properties font-family='Liberation Serif' font-size='16pt' "
                  "font-weight='bold'/><paragraph-properties margin-bottom='12pt' margin-left='18pt' "
                  "text-indent='6pt' line-height='150%'/></style><page-layout-properties page-width='7.5in' "
                  "page-height='10in' margin-left='45pt' margin-right='36pt' margin-top='30pt' margin-bottom='24pt'/>"
                  "</styles>");
        writeFile(P("layout/content.xml"),
                  "<document><style name='Child' parent-style-name='Base'><paragraph-properties text-align='center'/>"
                  "</style><style name='Regular'><text-properties font-weight='normal' color='#2266aa'/></style>"
                  "<body><text><p style-name='Child'>Inherited <span style-name='Regular'>Override</span></p>"
                  "</text></body></document>");
        for (bool word : {true, false}) {
            const QString path = P(word ? "layout.docx" : "layout.odt");
            const QStringList sources = word ? QStringList{P("layout/word")}
                                             : QStringList{P("layout/styles.xml"), P("layout/content.xml")};
            PackJob pack(sources, path + ".zip");
            QSignalSpy done(&pack, &Job::finished);
            pack.start();
            QVERIFY(done.wait(5000));
            QVERIFY(QFile::rename(path + ".zip", path));
            auto w = open({path});
            w->resize(1200, 750);
            auto* view = w->documentView();
            QTRY_VERIFY(view->isVisible());
            const qreal factor = view->logicalDpiY() / 72.;
            QTRY_COMPARE(view->width(), qRound(540 * factor));
            QVERIFY(qAbs(view->geometry().center().x() - view->parentWidget()->rect().center().x()) <= 1);
            auto* doc = view->document();
            QCOMPARE(doc->rootFrame()->frameFormat().leftMargin(), 45 * factor);
            const auto block = doc->firstBlock().blockFormat();
            QCOMPARE(block.alignment(), Qt::AlignHCenter);
            QCOMPARE(block.leftMargin(), 18 * factor);
            QCOMPARE(block.textIndent(), 6 * factor);
            QCOMPARE(block.bottomMargin(), 12 * factor);
            QCOMPARE(block.lineHeight(), 150.);
            const auto inherited = doc->find("Inherited").charFormat();
            QCOMPARE(inherited.fontPointSize(), 16.);
            QCOMPARE(inherited.fontWeight(), QFont::Bold);
            QCOMPARE(inherited.property(QTextFormat::FontFamilies).toStringList(), QStringList{"Liberation Serif"});
            const auto direct = doc->find("Override").charFormat();
            QCOMPARE(direct.fontWeight(), QFont::Normal);
            QCOMPARE(direct.foreground().color(), QColor("#2266aa"));
            QTest::keyClick(view, Qt::Key_Plus);
            QTRY_COMPARE(view->width(), qRound(540 * factor * 1.1));
            QCOMPARE(doc->find("Inherited").charFormat().fontPointSize(), 17.6);
            QTest::keyClick(view, Qt::Key_0);
            QTRY_COMPARE(view->width(), qRound(540 * factor));
            QCOMPARE(doc->find("Inherited").charFormat().fontPointSize(), 16.);
            writeFile(P("switch.md"), "# Switch");
            w->showFile(P("switch.md"));
            QTRY_COMPARE(doc->toPlainText(), QString("Switch"));
            QCOMPARE(view->width(), view->parentWidget()->width());
            QCOMPARE(doc->rootFrame()->frameFormat().leftMargin(), 16.);
        }
    }

    void officePageDetails()
    {
        QVERIFY(QDir().mkpath(P("details/word/_rels")));
        writeFile(P("details/word/_rels/document.xml.rels"),
                  "<Relationships><Relationship Id='h' Target='header1.xml'/>"
                  "<Relationship Id='f' Target='footer1.xml'/></Relationships>");
        writeFile(P("details/word/header1.xml"), "<hdr><p><r><t>Header</t></r></p></hdr>");
        writeFile(P("details/word/footer1.xml"), "<ftr><p><r><t>Footer</t></r></p></ftr>");
        writeFile(P("details/word/document.xml"),
                  "<document><body><p><pPr><tabs><tab pos='3600' val='right' leader='dot'/></tabs></pPr>"
                  "<r><rPr><rFonts ascii='Calibri'/></rPr><t>Index</t><tab/><t>42</t></r></p>"
                  "<tbl><tblPr><tblCellMar><left w='120'/></tblCellMar></tblPr>"
                  "<tr><tc><tcPr><vMerge val='restart'/><shd fill='ddeeff'/><vAlign val='center'/>"
                  "<tcBorders><top val='single' sz='12' color='224466'/><left val='nil'/></tcBorders>"
                  "</tcPr><p><r><t>Merged</t></r></p></tc><tc><p><r><t>First</t></r></p></tc></tr>"
                  "<tr><tc><tcPr><vMerge/></tcPr><p/></tc><tc><p><r><t>Second</t></r></p></tc></tr></tbl>"
                  "<p><r><t>Before</t><br type='page'/><t>After</t></r></p>"
                  "<sectPr><headerReference type='default' id='h'/><footerReference type='default' id='f'/>"
                  "</sectPr></body></document>");
        writeFile(P("details/styles.xml"),
                  "<styles><style name='Index'><paragraph-properties><tab-stops>"
                  "<tab-stop position='180pt' type='right' leader-style='dotted'/></tab-stops></paragraph-properties>"
                  "<text-properties font-name='Calibri'/></style><style name='Page'>"
                  "<paragraph-properties break-before='page'/></style><style name='Blue'>"
                  "<table-cell-properties background-color='#ddeeff' padding-left='6pt' vertical-align='middle' "
                  "border-left='none' border-top='1.5pt solid #224466'/></style>"
                  "<master-page><header><p>Header</p></header><footer><p>Footer</p></footer></master-page></styles>");
        writeFile(P("details/content.xml"),
                  "<document><body><text><p style-name='Index'>Index<tab/>42</p>"
                  "<table><table-row><table-cell number-rows-spanned='2' style-name='Blue'><p>Merged</p></table-cell>"
                  "<table-cell><p>First</p></table-cell></table-row><table-row><covered-table-cell/>"
                  "<table-cell><p>Second</p></table-cell></table-row></table>"
                  "<p>Before</p><p style-name='Page'>After</p></text></body></document>");
        for (bool word : {true, false}) {
            const QString path = P(word ? "details.docx" : "details.odt");
            const QStringList sources = word ? QStringList{P("details/word")}
                                             : QStringList{P("details/content.xml"), P("details/styles.xml")};
            PackJob pack(sources, path + ".zip");
            QSignalSpy done(&pack, &Job::finished);
            pack.start();
            QVERIFY(done.wait(5000));
            QVERIFY(QFile::rename(path + ".zip", path));
            auto w = open({path});
            auto* view = w->documentView();
            QTRY_VERIFY(view->isVisible());
            auto* doc = view->document();
            QVERIFY(doc->toPlainText().startsWith("Header"));
            QVERIFY(doc->toPlainText().endsWith("Footer"));
            const qreal factor = view->logicalDpiY() / 72.;
            const auto index = doc->find("Index");
            QCOMPARE(index.blockFormat().tabPositions().size(), 1);
            QCOMPARE(index.blockFormat().tabPositions().first().position, 180 * factor);
            QCOMPARE(index.blockFormat().tabPositions().first().type, QTextOption::RightTab);
            QCOMPARE(index.blockFormat().property(OfficeDocument::DotLeaders).toULongLong(), 1ULL);
            QCOMPARE(index.charFormat().property(QTextFormat::FontFamilies).toStringList(),
                     QStringList({"Calibri", "Carlito"}));
            auto* table = doc->find("Merged").currentTable();
            QVERIFY(table);
            QCOMPARE(table->cellAt(0, 0).rowSpan(), 2);
            QCOMPARE(table->cellAt(doc->find("Second")).column(), 1);
            const auto cell = table->cellAt(0, 0).format().toTableCellFormat();
            QCOMPARE(cell.topBorder(), 1.5 * factor);
            QCOMPARE(cell.leftBorder(), 0.);
            QCOMPARE(cell.topBorderBrush().color(), QColor("#224466"));
            QCOMPARE(cell.leftPadding(), 6 * factor);
            QCOMPARE(cell.background().color(), QColor("#ddeeff"));
            QCOMPARE(cell.verticalAlignment(), QTextCharFormat::AlignMiddle);
            QVERIFY(doc->find("After").blockFormat().pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore));
        }
    }

    void officeReading()
    {
        QVERIFY(QDir().mkpath(P("reading/word/_rels")));
        writeFile(P("reading/word/_rels/document.xml.rels"),
                  "<Relationships><Relationship Id='link' Type='r/hyperlink' TargetMode='External' "
                  "Target='https://example.com/doc'/><Relationship Id='local' Type='r/hyperlink' "
                  "TargetMode='External' Target='file:///missing'/></Relationships>");
        writeFile(P("reading/word/numbering.xml"),
                  "<numbering><abstractNum abstractNumId='7'><lvl ilvl='0'><numFmt val='upperRoman'/>"
                  "<lvlText val='(%1)'/></lvl><lvl ilvl='1'><numFmt val='lowerLetter'/></lvl></abstractNum>"
                  "<num numId='5'><abstractNumId val='7'/></num></numbering>");
        writeFile(P("reading/word/footnotes.xml"),
                  "<footnotes><footnote id='3'><p><r><t>Footnote text</t></r></p></footnote></footnotes>");
        writeFile(P("reading/word/endnotes.xml"),
                  "<endnotes><endnote id='3'><p><r><t>Endnote text</t></r></p></endnote></endnotes>");
        writeFile(P("reading/word/document.xml"),
                  "<document><body><p><hyperlink id='link'><r><t>Site</t></r></hyperlink>"
                  "<hyperlink id='local'><r><t>Local</t></r></hyperlink>"
                  "<r><rPr><highlight val='yellow'/><vertAlign val='superscript'/></rPr><t>High</t></r>"
                  "<r><rPr><vertAlign val='subscript'/></rPr><t>Low</t></r>"
                  "<r><rPr><position val='8'/><sz val='20'/></rPr><t>Raised</t></r>"
                  "<r><footnoteReference id='3'/><endnoteReference id='3'/></r></p>"
                  "<p><pPr><numPr><numId val='5'/></numPr></pPr><r><t>Match one</t></r></p>"
                  "<p><pPr><numPr><ilvl val='1'/><numId val='5'/></numPr></pPr><r><t>Nested</t></r></p>"
                  "<p><pPr><numPr><numId val='5'/></numPr></pPr><r><t>Match two</t></r></p></body></document>");
        writeFile(P("reading/content.xml"),
                  "<document><style name='High'><text-properties text-position='super 58%' background-color='#ffff00'/>"
                  "</style><style name='Low'><text-properties text-position='sub 58%'/></style>"
                  "<list-style name='L'><list-level-style-number level='1' num-format='I' num-prefix='(' num-suffix=')'/>"
                  "<list-level-style-number level='2' num-format='a'/></list-style><body><text><p>"
                  "<a href='https://example.com/doc'>Site</a><a href='file:///missing'>Local</a>"
                  "<span style-name='High'>High</span><span style-name='Low'>Low</span>"
                  "<note note-class='footnote'><note-citation>1</note-citation><note-body><p>Footnote text</p></note-body></note>"
                  "<note note-class='endnote'><note-citation>2</note-citation><note-body><p>Endnote text</p></note-body></note>"
                  "</p><list style-name='L'><list-item><p>Match one</p><list><list-item><p>Nested</p></list-item></list>"
                  "</list-item><list-item><p>Match two</p></list-item></list></text></body></document>");
        for (bool word : {true, false}) {
            const QString path = P(word ? "reading.docx" : "reading.odt");
            PackJob pack({P(word ? "reading/word" : "reading/content.xml")}, path + ".zip");
            QSignalSpy done(&pack, &Job::finished);
            pack.start();
            QVERIFY(done.wait(5000));
            QVERIFY(QFile::rename(path + ".zip", path));
            auto w = open({path});
            auto* view = w->documentView();
            QTRY_VERIFY(view->isVisible());
            auto* doc = view->document();
            QCOMPARE(doc->find("Site").charFormat().anchorHref(), QString("https://example.com/doc"));
            QVERIFY(!doc->find("Local").charFormat().isAnchor());
            {
                QMutexLocker lock(&launchedMutex());
                launchedForTests().clear();
            }
            const auto site = doc->find("Site");
            const QPoint point = view->cursorRect(site).center() - QPoint(3, 0);
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, point);
            emit view->anchorClicked(QUrl("file:///missing"));
            emit view->anchorClicked(QUrl("#note-1"));
            {
                QMutexLocker lock(&launchedMutex());
                QCOMPARE(launchedForTests(), QStringList{"open-url https://example.com/doc"});
            }
            QCOMPARE(doc->find("High").charFormat().verticalAlignment(), QTextCharFormat::AlignSuperScript);
            QCOMPARE(doc->find("High").charFormat().background().color(), QColor(Qt::yellow));
            QCOMPARE(doc->find("Low").charFormat().verticalAlignment(), QTextCharFormat::AlignSubScript);
            if (word)
                QCOMPARE(doc->find("Raised").charFormat().baselineOffset(), 40.);
            QVERIFY(doc->find("Footnote text").position() > doc->find("Match two").position());
            QVERIFY(!doc->find("Endnote text").isNull());
            QCOMPARE(doc->find("1").charFormat().anchorHref(), QString("#note-1"));
            const auto first = doc->find("Match one");
            const auto second = doc->find("Match two");
            QVERIFY(first.currentList());
            QCOMPARE(first.currentList(), second.currentList());
            QCOMPARE(first.currentList()->itemText(second.block()), QString("(II)"));
            const auto* nested = doc->find("Nested").currentList();
            QVERIFY(nested);
            QCOMPARE(nested->format().indent(), 2);
            QCOMPARE(nested->format().style(), QTextListFormat::ListLowerAlpha);

            QTest::keyClick(view, Qt::Key_F7);
            auto* search = qobject_cast<QLineEdit*>(QApplication::focusWidget());
            QVERIFY(search);
            QTest::keyClicks(search, "match");
            QTest::keyClick(search, Qt::Key_Return);
            QCOMPARE(view->textCursor().selectionStart(), first.selectionStart());
            QTest::keyClick(search, Qt::Key_F3);
            QCOMPARE(view->textCursor().selectionStart(), second.selectionStart());
            QTest::keyClick(search, Qt::Key_F3);
            QCOMPARE(view->textCursor().selectionStart(), first.selectionStart());
            QTest::keyClick(search, Qt::Key_F3, Qt::ShiftModifier);
            QCOMPARE(view->textCursor().selectionStart(), second.selectionStart());
            QTest::keyClick(search, Qt::Key_Escape);

            auto* fit = w->findChild<QCheckBox*>("fitWidth");
            QVERIFY(fit && fit->isVisible());
            QTest::keyClick(view, Qt::Key_W);
            QVERIFY(fit->isChecked());
            w->resize(720, 600);
            QTRY_COMPARE(view->width(), view->parentWidget()->width() - 40);
            QTRY_VERIFY(doc->find("High").charFormat().fontPointSize() < 11.);
            QCOMPARE(view->textCursor().selectedText(), QString("Match"));
            QTest::keyClick(view, Qt::Key_0);
            QVERIFY(!fit->isChecked());
        }
    }

    void docxMainPart()
    {
        QVERIFY(QDir().mkpath(P("alternate/word/_rels")));
        QVERIFY(QDir().mkpath(P("alternate/word/media")));
        QVERIFY(QDir().mkpath(P("alternate/_rels")));
        QVERIFY(QFile::copy(P("pic.png"), P("alternate/word/media/image.png")));
        writeFile(P("alternate/word/document2.xml"),
                  "<document><body><p><r><t>Second document</t><blip embed='pic'/></r></p></body></document>");
        writeFile(P("alternate/word/_rels/document2.xml.rels"),
                  "<Relationships><Relationship Id='pic' Target='media/image.png'/></Relationships>");
        writeFile(P("alternate/_rels/.rels"),
                  "<Relationships><Relationship Type='http://schemas.openxmlformats.org/officeDocument/2006/"
                  "relationships/officeDocument' Target='/word/document2.xml' Id='rId1'/></Relationships>");
        PackJob pack({P("alternate/word"), P("alternate/_rels")}, P("alternate.zip"));
        QSignalSpy done(&pack, &Job::finished);
        pack.start();
        QVERIFY(done.wait(5000));
        QVERIFY(QFile::rename(P("alternate.zip"), P("alternate.docx")));
        const auto preview = officePreview(P("alternate.docx"));
        QVERIFY(preview.error.isEmpty());
        QVERIFY(preview.office);
        QTextDocument doc;
        preview.office->render(&doc, 96, 1, false);
        QVERIFY(doc.toPlainText().contains("Second document"));
        QCOMPARE(preview.pictures.size(), 1);
    }

    void brokenOfficeDocument()
    {
        writeFile(P("broken.docx"), "not a zip");
        QVERIFY(!officePreview(P("broken.docx")).error.isEmpty());
    }

    void officePreviewLimits()
    {
        const QByteArray paragraph = "<p>" + QByteArray(100, 'x') + "</p>";
        writeFile(P("content.xml"), "<document><body><text>" + paragraph.repeated(3000)
                      + "<p>Beyond preview</p></text></body></document>");
        PackJob pack({P("content.xml")}, P("long.zip"));
        QSignalSpy done(&pack, &Job::finished);
        pack.start();
        QVERIFY(done.wait(5000));
        QVERIFY(QFile::rename(P("long.zip"), P("long.odt")));
        const auto preview = officePreview(P("long.odt"));
        QVERIFY(preview.error.isEmpty());
        QVERIFY(preview.office);
        QTextDocument doc;
        preview.office->render(&doc, 96, 1, false);
        QVERIFY(doc.toPlainText().contains("xxxxx"));
        QVERIFY(!doc.toPlainText().contains("Beyond preview"));
        QVERIFY(doc.toPlainText().endsWith(QStringLiteral("…")));
    }

    void folderAndArchiveContents()
    {
        QVERIFY(QDir().mkpath(P("box/inner")));
        writeFile(P("box/a.txt"), "a");
        writeFile(P("box/b.txt"), "bb");
        auto w = open({P("box")});
        QCOMPARE(w->kind(), PreviewKind::Folder);
        QTRY_COMPARE(w->contentsList()->topLevelItemCount(), 3);
        QCOMPARE(w->contentsList()->topLevelItem(0)->text(0), QString("inner"));  // folders first
        QVERIFY(w->richInfo().contains("1 folders, 2 files"));

        PackJob pack({P("box")}, P("box.zip"));
        QSignalSpy done(&pack, &Job::finished);
        pack.start();
        QVERIFY(done.wait(5000));
        auto z = open({P("box.zip")});
        QCOMPARE(z->kind(), PreviewKind::Archive);
        QTRY_COMPARE(z->contentsList()->topLevelItemCount(), 1);
        QCOMPARE(z->contentsList()->topLevelItem(0)->text(0), QString("box"));
        QVERIFY(z->richInfo().contains("2 files"));
    }

    void transparentImageBackground()
    {
        QImage image(64, 32, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QVERIFY(image.save(P("transparent.png")));
        auto w = open({P("transparent.png")});
        auto* view = w->imageView();
        QTRY_VERIFY(!view->image().isNull());
        const QImage rendered = view->viewport()->grab().toImage();
        QCOMPARE(rendered.pixelColor(rendered.rect().center()), QColor(Qt::white));
        QCOMPARE(rendered.pixelColor(0, 0), theme().window);
        QCOMPARE(view->image().pixelColor(32, 16).alpha(), 0);
    }

    void pdfFirstPage()
    {
        {
            QPdfWriter pdf(P("doc.pdf"));
            pdf.setTitle("Tandem test");
            QPainter p(&pdf);
            p.drawText(100, 100, "page one");
            pdf.newPage();
            p.drawText(100, 100, "page two");
        }
        auto w = open({P("doc.pdf")});
        QCOMPARE(w->kind(), PreviewKind::Pdf);
        QTRY_VERIFY(!w->imageView()->image().isNull());
        const QImage rendered = w->imageView()->viewport()->grab().toImage();
        QCOMPARE(rendered.pixelColor(rendered.rect().center()), QColor(Qt::white));
        QVERIFY(w->richInfo().contains("2 pages"));
        QVERIFY(w->richInfo().contains("Tandem test"));
    }

    void videoAndAudio()
    {
        if (QStandardPaths::findExecutable("ffmpeg").isEmpty() || QStandardPaths::findExecutable("ffprobe").isEmpty())
            QSKIP("ffmpeg not installed");
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i",
                                              "testsrc=duration=2:size=320x240:rate=10", "-pix_fmt", "yuv420p",
                                              P("clip.mp4")}), 0);
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "sine=frequency=440:duration=1",
                                              "-metadata", "title=Tone", "-metadata", "artist=Tandem", P("tone.mp3")}), 0);
        auto v = open({P("clip.mp4")});
        QCOMPARE(v->kind(), PreviewKind::Video);
        QTRY_VERIFY_WITH_TIMEOUT(!v->imageView()->image().isNull(), 15000);
        QCOMPARE(v->imageView()->image().size(), QSize(320, 240));
        QVERIFY(v->richInfo().contains("320 × 240"));
        auto a = open({P("tone.mp3")});
        QCOMPARE(a->kind(), PreviewKind::Audio);
        QTRY_VERIFY_WITH_TIMEOUT(a->richInfo().contains("Tandem — Tone"), 15000);
    }

    // Videos and music play in the viewer, but only when asked to (or with autoplay).
    void playback()
    {
        if (!MediaControls::available())
            QSKIP("built without Qt Multimedia");
        if (!QFile::exists(P("clip.mp4")))
            QSKIP("needs ffmpeg for the test video");
        QSettings().setValue("viewer/autoplay", false);
        auto v = open({P("clip.mp4"), P("hello.cpp")});
        MediaControls* media = v->mediaControls();
        QTRY_VERIFY(media->isVisible());
        QCOMPARE(media->source(), P("clip.mp4"));
        QVERIFY(!media->hasPlayer());  // nothing plays (or loads) by itself
        QTest::keyClick(v.get(), Qt::Key_M);  // tests stay quiet
        QSignalSpy frames(media, &MediaControls::frame);
        QTest::keyClick(v.get(), Qt::Key_Space);
        QVERIFY(media->hasPlayer());
        QTRY_VERIFY_WITH_TIMEOUT(!frames.isEmpty(), 15000);
        QTRY_COMPARE(v->imageView()->image().size(), QSize(320, 240));
        QTest::keyClick(v.get(), Qt::Key_Space);
        QTRY_VERIFY(!media->isPlaying());

        // A click anywhere on the bar jumps there.
        auto* bar = media->findChild<QWidget*>("seekBar");
        QVERIFY(bar);
        const auto at = [bar](double f) { return QPoint(6 + int((bar->width() - 12) * f), bar->height() / 2); };
        QTest::mouseClick(bar, Qt::LeftButton, {}, at(0.75));
        QTRY_VERIFY(qAbs(media->position() - 1500) < 200);

        // The next file stops it; a text file has no player bar.
        QTest::keyClick(v.get(), Qt::Key_N);
        QTRY_COMPARE(v->currentPath(), P("hello.cpp"));
        QVERIFY(!media->hasPlayer());
        QVERIFY(!media->isVisible());

        // Before playing too: it plays from there.
        auto c = open({P("clip.mp4")});
        auto* cBar = c->mediaControls()->findChild<QWidget*>("seekBar");
        QTRY_VERIFY(cBar->isVisible());
        QTest::mouseClick(cBar, Qt::LeftButton, {}, QPoint(cBar->width() / 2, cBar->height() / 2));
        QVERIFY(c->mediaControls()->hasPlayer());
        QTRY_VERIFY_WITH_TIMEOUT(c->mediaControls()->position() >= 900, 15000);
        c->mediaControls()->pause();

        // With autoplay on, it starts by itself.
        QSettings().setValue("viewer/autoplay", true);
        auto w = open({P("clip.mp4")});
        QTRY_VERIFY_WITH_TIMEOUT(w->mediaControls()->hasPlayer(), 15000);
        QSettings().setValue("viewer/autoplay", false);
        w->mediaControls()->toggleMute();  // back to sound on
    }

    void fontSample()
    {
        QString font;
#ifdef Q_OS_MACOS
        const QString fontRoot = QStringLiteral("/System/Library/Fonts");
#else
        const QString fontRoot = QStringLiteral("/usr/share/fonts");
#endif
        QDirIterator it(fontRoot, {"*.ttf", "*.otf"}, QDir::Files, QDirIterator::Subdirectories);
        if (it.hasNext())
            font = it.next();
        if (font.isEmpty())
            QSKIP("no font files found");
        QFile::copy(font, P("sample") + font.mid(font.lastIndexOf('.')));
        auto w = open({P("sample") + font.mid(font.lastIndexOf('.'))});
        QCOMPARE(w->kind(), PreviewKind::Font);
        QTRY_VERIFY(!w->imageView()->image().isNull());
        QVERIFY(!w->richInfo().isEmpty());  // family name
    }

    void infoView()
    {
        writeFile(P("info.txt"), "abc");
        auto w = open({P("info.txt")});
        QTest::keyClick(w.get(), Qt::Key_I);
        QTRY_COMPARE(w->mode(), ViewerWindow::Mode::Info);
        auto labels = [&] {
            QStringList out;
            for (QLabel* l : w->infoPage()->findChildren<QLabel*>())
                if (l->isVisible())
                    out << l->text();
            return out;
        };
        QTRY_VERIFY(labels().contains("info.txt"));
        QVERIFY(labels().contains("3 B"));
        const QStringList all = labels();
        QVERIFY(std::any_of(all.begin(), all.end(), [](const QString& s) { return s.startsWith("-rw"); }));
        // SHA-256 on demand.
        QPushButton* compute = nullptr;
        for (QPushButton* b : w->infoPage()->findChildren<QPushButton*>())
            if (b->isVisible())
                compute = b;
        QVERIFY(compute);
        compute->click();
        const QString expectedHash = QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        QTRY_COMPARE(compute->text(), expectedHash);
        // Clicking the computed hash copies it rather than recomputing.
        compute->click();
        QCOMPARE(QApplication::clipboard()->text(), expectedHash);
        QTest::keyClick(w.get(), Qt::Key_I);  // back to the content
        QTRY_COMPARE(w->mode(), ViewerWindow::Mode::Text);

        // Folders: counts right away, total size once calculated.
        QVERIFY(QDir().mkpath(P("tree/sub")));
        writeFile(P("tree/sub/x.bin"), QByteArray(5000, 'x'));
        auto d = open({P("tree")});
        QTest::keyClick(d.get(), Qt::Key_I);
        auto hasTotal = [&] {
            for (QLabel* l : d->infoPage()->findChildren<QLabel*>())
                if (l->text() == "4.88 KiB")
                    return true;
            return false;
        };
        QTRY_VERIFY(hasTotal());
    }

    void byteViewsCopySelectionAndSearchClose()
    {
        // Large text view: drag to select and Ctrl+C copies the selected bytes.
        auto w = open({P("big.log")});
        QVERIFY(w->usesLargeTextView());
        TextScrollView* big = w->largeTextView();
        QTRY_VERIFY(big->viewport()->width() > 200);
        // Wait for the first block to load into BlockCache.
        QTest::qWait(100);
        const QPoint from(8, 6);
        const QPoint to(120, 6);
        QTest::mousePress(big->viewport(), Qt::LeftButton, Qt::NoModifier, from);
        QTest::mouseMove(big->viewport(), to);
        QTest::mouseRelease(big->viewport(), Qt::LeftButton, Qt::NoModifier, to);
        QVERIFY(big->hasSelection());
        QApplication::clipboard()->clear();
        QTest::keyClick(big, Qt::Key_C, Qt::ControlModifier);
        QVERIFY(QApplication::clipboard()->text().startsWith(QStringLiteral("line 0")));

        // Search bar close button hides the bar.
        QTest::keyClick(w.get(), Qt::Key_F7);
        auto* closeBtn = w->findChild<QToolButton*>(QStringLiteral("searchClose"));
        QVERIFY(closeBtn);
        QTRY_VERIFY(closeBtn->isVisible());
        closeBtn->click();
        QVERIFY(!closeBtn->isVisible());

        // Hex view: drag in hex column and Ctrl+C copies space-separated hex bytes.
        auto hw = open({P("blob.bin")});
        QCOMPARE(hw->mode(), ViewerWindow::Mode::Hex);
        HexView* hex = hw->hexView();
        QTest::qWait(100);
        const int cw = qMax(1, QFontMetrics(monoFont()).horizontalAdvance(QLatin1Char('M')));
        const int hexX = 8 + 10 * cw;
        const QPoint hFrom(hexX, 6);
        const QPoint hTo(hexX + 11 * cw, 6);
        QTest::mousePress(hex->viewport(), Qt::LeftButton, Qt::NoModifier, hFrom);
        QTest::mouseMove(hex->viewport(), hTo);
        QTest::mouseRelease(hex->viewport(), Qt::LeftButton, Qt::NoModifier, hTo);
        QVERIFY(hex->hasSelection());
        QApplication::clipboard()->clear();
        QTest::keyClick(hex, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("7f 45 4c 46"));

        // Markdown link clicks go through openExternally(), caught by the test launch guard.
        writeFile(P("links.md"), "[Site](https://example.com)\n");
        auto mw = open({P("links.md")});
        QTRY_VERIFY(mw->documentView()->isVisible());
        {
            QMutexLocker lock(&launchedMutex());
            launchedForTests().clear();
        }
        emit mw->documentView()->anchorClicked(QUrl(QStringLiteral("https://example.com")));
        {
            QMutexLocker lock(&launchedMutex());
            QVERIFY(launchedForTests().contains(QStringLiteral("open-url https://example.com")));
        }
    }

    void escapeCloses()
    {
        auto w = open({P("hello.cpp")});
        QTest::keyClick(w.get(), Qt::Key_Escape);
        QTRY_VERIFY(!w->isVisible());
    }
};

QTEST_MAIN(TestViewer)
#include "test_viewer.moc"
