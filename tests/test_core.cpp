#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cassert>
#include <chrono>
#include <iostream>
#include <random>
#include <thread>
#include <vector>

#include "annotation/annotation_engine.h"
#include "capture/stitcher.h"
#include "core/clipboard.h"
#include "core/config.h"
#include "core/platform.h"
#include "core/reliability.h"
#include <QPainter>
#include "ocr/ocr_engine.h"
#include "ocr/qr_decoder.h"
#include "recorder/screen_recorder.h"
#include "ui/theme.h"
#include "x11/global_hotkeys.h"

using namespace fanpin;

static void testReliability() {
    IdempotentGate gate;
    assert(gate.acquire());
    assert(!gate.acquire());
    gate.release();
    gate.release();
    assert(gate.acquire());
    gate.release();

    Debouncer deb(0.06, 0.01);
    assert(deb.allow("k1"));
    assert(!deb.allow("k1"));
    assert(deb.allow("k2"));
    std::this_thread::sleep_for(std::chrono::milliseconds(85));
    assert(deb.allow("k1"));

    int attempts = 0;
    int val = retryWithJitter([&]() {
        ++attempts;
        if (attempts < 3) throw std::runtime_error("transient");
        return 42;
    }, 3, 0.01, 0.05);
    assert(val == 42 && attempts == 3);

    std::vector<std::string> order;
    ResourceGuard rg;
    rg.registerCleanup("first", [&]() { order.push_back("first"); });
    rg.registerCleanup("second", [&]() { order.push_back("second"); });
    rg.registerCleanup("broken", [&]() { throw std::runtime_error("boom"); });
    rg.cleanupAll();
    rg.cleanupAll();
    assert(order.size() == 2 && order[0] == "second" && order[1] == "first");
    std::cout << "[PASS] testReliability\n";
}

static void testConfigAndRecovery() {
    QTemporaryDir tmp;
    assert(tmp.isValid());
    QString cfgPath = tmp.filePath("config.json");
    ConfigManager mgr(cfgPath);
    AppConfig c = mgr.current();
    c.theme = "light";
    c.recorder.fps = 60;
    assert(mgr.save(c));

    ConfigManager mgr2(cfgPath);
    assert(mgr2.current().theme == "light");
    assert(mgr2.current().recorder.fps == 60);

    // Corrupt config and verify automatic backup + recovery
    QFile f(cfgPath);
    assert(f.open(QIODevice::WriteOnly));
    f.write("{corrupt json");
    f.close();

    ConfigManager mgr3(cfgPath);
    assert(mgr3.current().theme == "system");
    assert(QFile::exists(cfgPath + ".bak"));
    std::cout << "[PASS] testConfigAndRecovery\n";
}

static void testClipboardAndHotkeys() {
    auto c1 = parseColorString("#3B82F6");
    assert(c1.has_value() && c1->red() == 59 && c1->green() == 130 && c1->blue() == 246);
    auto c2 = parseColorString("#fff");
    assert(c2.has_value() && c2->red() == 255);
    auto c3 = parseColorString("rgb(10, 20, 30)");
    assert(c3.has_value() && c3->blue() == 30);
    assert(!parseColorString("not a color").has_value());
    assert(formatColor(*c1, "HEX") == "#3B82F6");
    assert(formatColor(*c1, "RGB") == "rgb(59, 130, 246)");

    auto hk1 = parseHotkeyString("Ctrl+1");
    assert(hk1.has_value() && hk1->keySymName == "1" && hk1->modifiers != 0);
    auto hk2 = parseHotkeyString("Ctrl+Shift+R");
    assert(hk2.has_value() && hk2->keySymName == "r");
    auto hk3 = parseHotkeyString("F1");
    assert(hk3.has_value() && hk3->keySymName == "F1" && hk3->modifiers == 0);
    assert(!parseHotkeyString("BadMod+X").has_value());
    std::cout << "[PASS] testClipboardAndHotkeys\n";
}

static void testAnnotationsAndOcrParser() {
    AnnotationStack stack;
    assert(stack.nextStepNumber() == 1);
    AnnotationItem s1;
    s1.tool = "step";
    s1.stepNum = 1;
    s1.points = {QPointF(10, 10)};
    stack.push(s1);
    assert(stack.nextStepNumber() == 2);
    assert(stack.undo());
    assert(stack.items().empty());
    assert(stack.redo());
    assert(stack.items().size() == 1);

    QString tsv =
        "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\ttop\twidth\theight\tconf\ttext\n"
        "5\t1\t1\t1\t1\t1\t10\t20\t40\t18\t95\tHello\n"
        "5\t1\t1\t1\t1\t2\t55\t20\t45\t18\t92\tFanPin\n";
    auto boxes = parseTesseractTsv(tsv);
    assert(boxes.size() == 1);
    assert(boxes[0].text == "Hello FanPin");
    assert(boxes[0].rect.contains(QPoint(15, 25)));
    std::cout << "[PASS] testAnnotationsAndOcrParser\n";
}

static void testStitcher() {
    QImage tall(160, 360, QImage::Format_RGB888);
    std::mt19937 rng(42);
    for (int y = 0; y < tall.height(); ++y) {
        uchar* row = tall.scanLine(y);
        for (int x = 0; x < tall.width() * 3; ++x) {
            row[x] = static_cast<uchar>(rng() & 0xFF);
        }
    }
    LongScreenshotStitcher stitcher(true);
    QImage f1 = tall.copy(0, 0, 160, 180); f1.setDevicePixelRatio(1.5);
    QImage f2 = tall.copy(0, 70, 160, 180); f2.setDevicePixelRatio(1.5);
    QImage f3 = tall.copy(0, 140, 160, 180); f3.setDevicePixelRatio(1.5);
    auto [ok1, m1] = stitcher.appendFrame(f1);
    auto [ok2, m2] = stitcher.appendFrame(f2);
    auto [ok3, m3] = stitcher.appendFrame(f3);
    assert(ok1 && ok2 && ok3);
    assert(stitcher.resultImage().devicePixelRatio() == 1.0);
    assert(std::abs(stitcher.resultImage().height() - 320) <= 2);
    // Verify right-edge pixels match ground truth (no DPR scaling / uninitialized garbage)
    assert(stitcher.resultImage().pixelColor(155, 250) == tall.pixelColor(155, 250));
    assert(stitcher.cropBeforeCurrent());
    assert(std::abs(stitcher.resultImage().height() - 180) <= 2);
    // Realistic webpage regression: white background, text lines, floating bottom bar,
    // floating middle scroll button, and large 65% viewport scroll jumps!
    QImage page(420, 1200, QImage::Format_RGB888);
    page.fill(QColor(250, 250, 252));
    {
        QPainter pp(&page);
        for (int line = 0; line < 36; ++line) {
            int y = 50 + line * 30;
            // Vary bar lengths and positions per line like real paragraphs
            int xStart = 35 + ((line * 19) % 40);
            int w = 140 + ((line * 73) % 200);
            pp.fillRect(xStart, y, w, 10, QColor(35 + (line * 7) % 60, 40, 50));
            pp.fillRect(xStart + 12, y + 13, w / 2, 5, QColor(120, 125, 135));
        }
        pp.end();
    }
    auto makeViewport = [&](int scrollY) {
        QImage vp = page.copy(0, scrollY, 420, 400);
        QPainter pp(&vp);
        // Floating middle down-arrow button (stationary across frames!)
        pp.setBrush(Qt::white);
        pp.setPen(QColor(200, 200, 200));
        pp.drawEllipse(195, 290, 32, 32);
        // Fixed bottom floating input bar (stationary across frames!)
        pp.fillRect(40, 336, 340, 48, QColor(245, 245, 248));
        pp.drawRect(40, 336, 340, 48);
        pp.end();
        return vp;
    };
    LongScreenshotStitcher webStitcher(true);
    auto [w1, wm1] = webStitcher.appendFrame(makeViewport(0));
    auto [w2, wm2] = webStitcher.appendFrame(makeViewport(240)); // 60% viewport jump!
    auto [w3, wm3] = webStitcher.appendFrame(makeViewport(490)); // 62.5% viewport jump!
    auto [w4, wm4] = webStitcher.appendFrame(makeViewport(650)); // 40% jump!
    assert(w1 && w2 && w3 && w4);
    assert(std::abs(webStitcher.resultImage().height() - (400 + 650)) <= 4);

    // Uniform full-width CJK-style paragraph regression (identical line widths & line spacing,
    // differing only in fine character glyph strokes inside each line)
    QImage textPage(560, 1400, QImage::Format_RGB888);
    textPage.fill(QColor(255, 255, 255));
    {
        QPainter tp(&textPage);
        std::mt19937 gRng(2026);
        for (int i = 0; i < 42; ++i) {
            int baseY = 30 + i * 32;
            // Every single line spans exact same x=[32..524] so coarse low-bin profiles collide!
            for (int gx = 32; gx < 520; gx += 16) {
                uint32_t mask = gRng();
                for (int sy = 0; sy < 14; sy += 2) {
                    for (int sx = 0; sx < 12; sx += 3) {
                        if ((mask >> ((sy + sx) % 31)) & 1u) {
                            tp.fillRect(gx + sx, baseY + sy, 2, 2, QColor(32, 35, 40));
                        }
                    }
                }
            }
        }
        tp.end();
    }
    LongScreenshotStitcher textStitcher(true);
    auto [t1, tm1] = textStitcher.appendFrame(textPage.copy(0, 0, 560, 460));
    auto [t2, tm2] = textStitcher.appendFrame(textPage.copy(0, 185, 560, 460));
    auto [t3, tm3] = textStitcher.appendFrame(textPage.copy(0, 391, 560, 460));
    auto [t4, tm4] = textStitcher.appendFrame(textPage.copy(0, 623, 560, 460));
    assert(t1 && t2 && t3 && t4);
    assert(std::abs(textStitcher.resultImage().height() - (460 + 623)) <= 3);

    // JLCPCB-like layout regression: fixed top header, fixed bottom bar, wide fixed left sidebar
    // with a moving scrollspy active dot, and wide fixed right summary sidebar (must NOT duplicate!).
    QImage jlcContent(440, 1600, QImage::Format_RGB888);
    jlcContent.fill(QColor(255, 255, 255));
    {
        QPainter jp(&jlcContent);
        std::mt19937 jRng(777);
        for (int i = 0; i < 48; ++i) {
            int y = 20 + i * 32;
            int bx = 18 + (jRng() % 40);
            int bw = 120 + (jRng() % 240);
            jp.fillRect(bx, y, bw, 12, QColor(45 + (i * 11) % 100, 95 + (i * 7) % 100, 210));
            jp.fillRect(bx + 8, y + 16, bw / 2, 6, QColor(140, 145, 155));
        }
        jp.end();
    }
    auto makeJlcViewport = [&](int scrollY, int activeTab) {
        QImage vp(900, 600, QImage::Format_RGB888);
        vp.fill(QColor(246, 248, 252));
        QPainter jp(&vp);
        // Fixed left sidebar (0..180) with subtle moving scrollspy indicator
        jp.fillRect(0, 0, 180, 600, QColor(250, 251, 253));
        for (int t = 0; t < 6; ++t) {
            jp.fillRect(36, 110 + t * 56, 100, 14, QColor(180, 185, 195));
        }
        jp.fillRect(16, 110 + activeTab * 56, 6, 16, QColor(22, 119, 255)); // moving scrollspy dot!

        // Scrolling center column (180..620)
        jp.drawImage(180, 64, jlcContent, 0, scrollY, 440, 480);

        // Fixed right summary sidebar (620..900) with dark 3D preview box & blue button
        jp.fillRect(620, 0, 280, 600, QColor(255, 255, 255));
        jp.fillRect(640, 80, 240, 140, QColor(20, 30, 25)); // dark PCB preview box
        jp.fillRect(640, 260, 240, 42, QColor(22, 119, 255)); // Submit Order button
        jp.fillRect(640, 320, 180, 14, QColor(60, 65, 75));

        // Fixed top header (0..64)
        jp.fillRect(0, 0, 900, 64, QColor(235, 240, 248));
        jp.fillRect(24, 20, 220, 24, QColor(30, 80, 180));

        // Fixed bottom bar (544..600)
        jp.fillRect(0, 544, 900, 56, QColor(240, 242, 246));
        jp.fillRect(640, 558, 180, 28, QColor(255, 140, 0));
        jp.end();
        return vp;
    };
    LongScreenshotStitcher jlcStitcher(true);
    auto [j1, jm1] = jlcStitcher.appendFrame(makeJlcViewport(0, 0));
    auto [j2, jm2] = jlcStitcher.appendFrame(makeJlcViewport(220, 1));
    auto [j3, jm3] = jlcStitcher.appendFrame(makeJlcViewport(460, 2));
    auto [j4, jm4] = jlcStitcher.appendFrame(makeJlcViewport(700, 3));
    assert(j1 && j2 && j3 && j4);
    assert(std::abs(jlcStitcher.resultImage().height() - (600 + 700)) <= 4);
    // Verify the right sidebar did NOT duplicate vertically into the lower half of the canvas!
    QColor rightMidSample = jlcStitcher.resultImage().pixelColor(760, 800);
    assert(rightMidSample.red() > 235 && rightMidSample.green() > 235 && rightMidSample.blue() > 235);

    std::cout << "[PASS] testStitcher\n";
}

static void testRecorderAndTheme() {
    QRect aligned = alignEvenRegion(QRect(15, 25, 641, 483));
    assert(aligned.width() == 640 && aligned.height() == 482);

    RecorderConfig rcfg;
    rcfg.format = "mp4";
    rcfg.fps = 30;
    rcfg.recordAudio = true;
    auto args = buildFfmpegX11Args(QRect(15, 25, 641, 483), "/tmp/out.mp4", rcfg, ":0");
    assert(args.contains("x11grab"));
    assert(args.contains("640x482"));
    assert(args.contains(":0+15,25"));
    assert(args.contains("pulse"));
    assert(args.contains("libx264"));
    assert(args.contains("-thread_queue_size"));
    assert(args.contains("1:a"));

    rcfg.audioSource = "both";
    auto dualArgs = buildFfmpegX11Args(QRect(0, 0, 640, 480), "/tmp/dual.mp4", rcfg, ":0");
    assert(dualArgs.contains("-filter_complex"));
    assert(dualArgs.contains("[aout]"));

    rcfg.audioSource = "multi";
    auto multiArgs = buildFfmpegX11Args(QRect(0, 0, 640, 480), "/tmp/multi.mp4", rcfg, ":0");
    assert(multiArgs.contains("-filter_complex"));
    assert(multiArgs.contains("[a_mix]"));
    assert(multiArgs.contains("[sys_iso]"));
    assert(multiArgs.contains("[mic_iso]"));
    assert(multiArgs.contains("title=Mixed"));
    assert(multiArgs.contains("title=System Audio"));
    assert(multiArgs.contains("title=Microphone"));
    assert(multiArgs.contains("-disposition:a:0"));
    assert(multiArgs.contains("default"));

    auto rawArgs = buildFfmpegRawVideoArgs(QSize(641, 483), "bgra", "/tmp/wl.mp4", rcfg);
    assert(rawArgs.contains("rawvideo"));
    assert(rawArgs.contains("bgra"));
    assert(rawArgs.contains("640x482"));
    assert(rawArgs.contains("pipe:0"));
    assert(!rawArgs.contains("x11grab"));
    assert(rawArgs.contains("-shortest"));
    assert(rawArgs.contains("[a_mix]"));

    // Actual FFmpeg 2-pass GIF conversion smoke test
    if (!QStandardPaths::findExecutable("ffmpeg").isEmpty()) {
        QTemporaryDir tmp;
        QString src = tmp.filePath("src.mp4");
        QString dst = tmp.filePath("dst.gif");
        QProcess p;
        p.start("ffmpeg", {"-y", "-f", "lavfi", "-i", "testsrc=duration=0.4:size=64x64:rate=10", "-pix_fmt", "yuv420p", src});
        assert(p.waitForFinished(15000) && p.exitCode() == 0);
        QString err;
        assert(convertVideoToGif(src, dst, 10, &err));
        assert(QFile::exists(dst) && QFile(dst).size() > 100);
    }

    auto dark = getTheme("dark");
    auto light = getTheme("light");
    assert(buildGlobalQss(dark).contains(dark.bgSurface));
    assert(buildGlobalQss(light).contains(light.accent));
    std::cout << "[PASS] testRecorderAndTheme\n";
}


static void testQrDecoder() {
    QString norm;
    assert(classifyQrUrl("https://github.com/google", &norm) && norm == "https://github.com/google");
    assert(classifyQrUrl("www.example.com/abc", &norm) && norm == "https://www.example.com/abc");
    assert(!classifyQrUrl("普通中文文本 12345", &norm));

    if (!QStandardPaths::findExecutable("qrencode").isEmpty()) {
        QTemporaryDir tmp;
        QString qr1Path = tmp.filePath("qr1.png");
        QString qr2Path = tmp.filePath("qr2.png");

        QProcess p1;
        p1.start("qrencode", {"-s", "6", "-m", "2", "-o", qr1Path, "https://github.com/fanpin/demo"});
        assert(p1.waitForFinished(5000) && p1.exitCode() == 0);

        QProcess p2;
        p2.start("qrencode", {"-s", "6", "-m", "2", "-o", qr2Path, "FanPin二维码测试文本"});
        assert(p2.waitForFinished(5000) && p2.exitCode() == 0);

        QImage q1(qr1Path), q2(qr2Path);
        assert(!q1.isNull() && !q2.isNull());

        // Composite both QR codes side-by-side onto a single screenshot canvas
        QImage canvas(q1.width() + q2.width() + 90, std::max(q1.height(), q2.height()) + 60, QImage::Format_RGB32);
        canvas.fill(Qt::white);
        QPainter painter(&canvas);
        painter.drawImage(20, 30, q1);
        painter.drawImage(q1.width() + 70, 30, q2);
        painter.end();

        auto results = decodeQrCodes(canvas);
        assert(results.size() == 2);
        assert(results[0].text == "https://github.com/fanpin/demo" && results[0].isUrl);
        assert(results[1].text == "FanPin二维码测试文本" && !results[1].isUrl);
        assert(!results[0].rect.intersects(results[1].rect));
    }
    std::cout << "[PASS] testQrDecoder\n";
}

static void testPlatformDualBackend() {
    assert(detectSessionBackend("wayland", "", ":0", "") == DisplayBackend::Wayland);
    assert(detectSessionBackend("", "wayland-0", ":0", "") == DisplayBackend::Wayland);
    assert(detectSessionBackend("x11", "", ":0", "") == DisplayBackend::X11);
    assert(detectSessionBackend("", "", ":0", "") == DisplayBackend::X11);
    assert(detectSessionBackend("x11", "", ":0", "wayland") == DisplayBackend::Wayland);
    assert(detectSessionBackend("wayland", "wayland-0", ":0", "xcb") == DisplayBackend::X11);
    assert(detectSessionBackend("wayland", "wayland-0", ":0", "offscreen") == DisplayBackend::Offscreen);

    assert(preferredQtQpaPlatform("wayland", "wayland-0", ":0", "") == "wayland;xcb");
    assert(preferredQtQpaPlatform("x11", "", ":0", "") == "xcb");
    assert(preferredQtQpaPlatform("wayland", "wayland-0", ":0", "xcb") == "xcb");
    assert(preferredQtQpaPlatform("x11", "", ":0", "wayland;xcb") == "wayland;xcb");

    // Verify capability probe runs safely without crashing or opening GUI windows
    const auto caps = probeWaylandCapabilities();
    const QString summary = formatWaylandCapabilitiesSummary(caps);
    assert(summary.contains("portal=") && summary.contains("grim="));
    std::cout << "[PASS] testPlatformDualBackend (" << summary.toStdString() << ")\n";
}

static void testRowSigAndPunctuation() {
    // 1. Row-signature stitcher: unchanged frame (delta=0), white-background chat scroll, non-match
    {
        QImage full(240, 600, QImage::Format_RGB888);
        full.fill(Qt::white);
        QPainter p(&full);
        for (int i = 0; i < 12; ++i) {
            int y = 20 + i * 48;
            p.setBrush((i % 2 == 0) ? QColor(235, 240, 246) : QColor(186, 220, 250));
            p.setPen(Qt::NoPen);
            int x = (i % 2 == 0) ? 16 : 96;
            p.drawRoundedRect(QRect(x, y, 128, 30), 8, 8);
            // Draw distinct deterministic glyph-like bars (no QFontDatabase needed in QCoreApplication)
            p.setBrush(QColor(35, 45, 60));
            for (int k = 0; k < 5; ++k) {
                int bw = 10 + ((i * 7 + k * 5) % 14);
                int by = y + 8 + ((i + k) % 3) * 4;
                p.drawRect(x + 8 + k * 22, by, bw, 3);
            }
        }
        p.end();

        LongScreenshotStitcher st(true);
        QImage f1 = full.copy(0, 0, 240, 320);
        auto [ok1, m1] = st.appendFrame(f1);
        assert(ok1 && st.frameCount() == 1);

        // Identical frame => delta=0 unchanged (NOT match failure!)
        auto [okSame, mSame] = st.appendFrame(f1.copy());
        assert(!okSame && mSame == "画面未变化" && st.frameCount() == 1);

        // Scrolled down by 110px (overlap = 210px on sparse white chat UI)
        QImage f2 = full.copy(0, 110, 240, 320);
        auto [ok2, m2] = st.appendFrame(f2);
        assert(ok2 && st.frameCount() == 2);
        assert(std::abs(st.resultImage().height() - 430) <= 4);

        // Completely unrelated non-matching frame => rejected gracefully
        QImage noise(240, 320, QImage::Format_RGB888);
        noise.fill(QColor(20, 90, 40));
        QPainter np(&noise);
        np.setPen(QColor(255, 200, 0));
        for (int y = 0; y < 320; y += 17) np.drawLine(0, y, 240, (y * 3) % 320);
        np.end();
        auto [okBad, mBad] = st.appendFrame(noise);
        assert(!okBad && st.frameCount() == 2);

        // Upward scroll: back INSIDE already-stitched canvas (no failure, no duplicate growth)
        QImage fBack = full.copy(0, 40, 240, 320);
        auto [okBack, mBack] = st.appendFrame(fBack);
        assert(!okBack && mBack == "已在当前长图范围内" && st.frameCount() == 2);
        assert(std::abs(st.resultImage().height() - 430) <= 4);

        // Upward scroll: PREPEND beyond canvas top on sparse white chat UI
        LongScreenshotStitcher stUp(true);
        QImage u1 = full.copy(0, 200, 240, 320);
        auto [uok1, um1] = stUp.appendFrame(u1);
        assert(uok1 && stUp.frameCount() == 1);
        QImage u2 = full.copy(0, 90, 240, 320);
        auto [uok2, um2] = stUp.appendFrame(u2);
        assert(uok2 && stUp.frameCount() == 2);
        assert(std::abs(stUp.resultImage().height() - 430) <= 4);

        // Subpixel / anti-aliasing jitter fallback (~200px overlap): downward, inside, upward prepend
        auto jitterImg = [](const QImage& src) {
            QImage out = src.copy();
            for (int y = 0; y < out.height(); ++y) {
                uchar* row = out.scanLine(y);
                for (int x = 0; x < out.width() * 3; ++x) {
                    int delta = ((x + y) % 3 == 0) ? 9 : (((x + y) % 3 == 1) ? -8 : 5);
                    row[x] = static_cast<uchar>(std::clamp(static_cast<int>(row[x]) + delta, 0, 255));
                }
            }
            return out;
        };
        LongScreenshotStitcher stAa(true);
        QImage a1 = full.copy(0, 120, 240, 320); // rows 120..439
        assert(stAa.appendFrame(a1).first);
        // Downward with only 200px overlap (shift = 120px) + AA jitter breaking exact rowsig
        QImage a2 = jitterImg(full.copy(0, 240, 240, 320)); // rows 240..559 (overlap 200px)
        auto [aok2, am2] = stAa.appendFrame(a2);
        assert(aok2 && stAa.frameCount() == 2);
        assert(std::abs(stAa.resultImage().height() - 440) <= 6);
        // Inside-canvas with AA jitter
        QImage aIn = jitterImg(full.copy(0, 180, 240, 320));
        auto [aokIn, amIn] = stAa.appendFrame(aIn);
        assert(!aokIn && amIn == "已在当前长图范围内" && stAa.frameCount() == 2);
        // Upward prepend with only 200px overlap (prepend = 120px) + AA jitter
        QImage aUp = jitterImg(full.copy(0, 0, 240, 320)); // rows 0..319 (overlap 200px with canvas top 120)
        auto [aokUp, amUp] = stAa.appendFrame(aUp);
        assert(aokUp && stAa.frameCount() == 3);
        assert(std::abs(stAa.resultImage().height() - 560) <= 6);
    }

    // 2. Context-aware CJK punctuation normalizer
    assert(normalizeCjkPunctuation("你好,世界.") == "你好，世界。");
    assert(normalizeCjkPunctuation("注意:这里(重要);真的吗!?") == "注意：这里（重要）；真的吗！？");
    assert(normalizeCjkPunctuation("时间12：30：45和版本3。14") == "时间12:30:45和版本3.14");
    assert(normalizeCjkPunctuation("访问 https://example.com/a.html 或 /tmp/fanpin.log") ==
           "访问 https://example.com/a.html 或 /tmp/fanpin.log");
    assert(normalizeCjkPunctuation("foo(bar), baz: 12:34") == "foo(bar), baz: 12:34");

    std::cout << "[PASS] testRowSigAndPunctuation\n";
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    testReliability();
    testConfigAndRecovery();
    testClipboardAndHotkeys();
    testAnnotationsAndOcrParser();
    testStitcher();
    testRowSigAndPunctuation();
    testRecorderAndTheme();
    testQrDecoder();
    testPlatformDualBackend();
    std::cout << "ALL NATIVE C++ TESTS PASSED!\n";
    return 0;
}
