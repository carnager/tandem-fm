// F3 viewer: modes, large files, search, navigation (run offscreen).

#include "TestLaunchGuard.h"
#include "ui/Theme.h"
#include "ui/viewer/ByteViews.h"
#include "ui/viewer/ImageView.h"
#include "ui/viewer/MediaControls.h"
#include "ui/viewer/ViewerWindow.h"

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
#include <QImage>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSignalSpy>
#include <QTextBlock>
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
                  "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>Cell</w:t></w:r></w:p></w:tc></w:tr></w:tbl>"
                  "<w:p><w:r><a:blip r:embed='r1'/></w:r></w:p></w:body></w:document>");
        writeFile(P("word/_rels/document.xml.rels"),
                  "<Relationships><Relationship Id='r1' Target='media/pic.png'/></Relationships>");
        writeFile(P("content.xml"),
                  "<document xmlns:text='urn:text' xmlns:style='urn:style' xmlns:draw='urn:draw'>"
                  "<style:style style:name='T'><style:text-properties font-weight='bold' font-style='italic' "
                  "text-underline-style='solid'/></style:style><body><text>"
                  "<text:h text:outline-level='1'>Title</text:h>"
                  "<text:p><text:span text:style-name='T'>&lt;test&gt;</text:span></text:p>"
                  "<text:list><text:list-item><text:p>Item</text:p></text:list-item></text:list>"
                  "<table><table-row><table-cell><text:p>Cell</text:p></table-cell></table-row></table>"
                  "<text:p><draw:image href='Pictures/pic.png'/><draw:image href='file:///missing.png'/></text:p>"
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
            QVERIFY(doc->find("Cell").currentTable());
            const QImage image = doc->resource(QTextDocument::ImageResource, QUrl("office:1")).value<QImage>();
            QCOMPARE(image.size(), QSize(64, 32));
            QCOMPARE(doc->toPlainText().count(QChar::ObjectReplacementCharacter), 1);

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
        QVERIFY(preview.html.contains("Second document"));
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
        QVERIFY(preview.html.contains("xxxxx"));
        QVERIFY(!preview.html.contains("Beyond preview"));
        QVERIFY(preview.html.endsWith(QStringLiteral("<p>…</p>")));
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
