// Clipwisp — drag a region, it lands on the clipboard. No windows afterwards.
//
// Flow:
//   1. Freeze the whole desktop via KWin's org.kde.KWin.ScreenShot2 D-Bus API.
//   2. Show a fullscreen overlay on every monitor with the frozen image, dimmed.
//   3. Drag a rectangle (it can span monitors). A plain click or Enter takes the
//      whole monitor. Esc or right-click cancels.
//   4. The cropped image goes on the clipboard as PNG, the overlays close, and
//      the process waits in the background until something else owns the
//      clipboard (on Wayland the clipboard contents live in the owning process).
//
// The overlays are layer-shell surfaces (like Plasma's panels and Spectacle's
// region picker), not normal windows: KWin does not run its open/close
// animations on them, and they never show up in the task manager.
//
// Footprint: only QtGui (no QtWidgets, no style), the generic platform theme
// instead of KDE's (which drags in KIO, Solid, icon themes...), and no EGL, so
// the GPU drivers and LLVM are never loaded. The overlays draw straight from
// the one screenshot buffer and only repaint what the selection touched.

#include <QBuffer>
#include <QClipboard>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusUnixFileDescriptor>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QRasterWindow>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>

#include <LayerShellQt/Window>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <malloc.h>
#include <poll.h>
#include <sys/file.h>
#include <unistd.h>

namespace {

constexpr int kMinDrag = 4;              // smaller than this counts as a click
const QColor kAccent(0x3d, 0xae, 0xe9);  // Breeze highlight blue
const QColor kDim(0, 0, 0, 120);
const QColor kLabelBg(0, 0, 0, 180);
// Qt maps PNG "quality" to zlib level as (100 - q) * 9 / 91: 70 gives level 2,
// about 5x faster than the default for ~3% larger files.
constexpr int kPngQuality = 70;

// ---------------------------------------------------------------------------
// Screenshot via KWin

// Reads exactly `size` bytes. Gives up if KWin stalls for `timeoutMs`, so a
// broken compositor can never leave Clipwisp hanging (and holding the lock
// that keeps the next shortcut press from working).
bool readFully(int fd, uchar *dst, qsizetype size, int timeoutMs = 5000)
{
    while (size > 0) {
        pollfd pfd{fd, POLLIN, 0};
        const int ready = ::poll(&pfd, 1, timeoutMs);
        if (ready == 0) {
            return false;  // timed out
        }
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        const ssize_t n = ::read(fd, dst, size_t(size));
        if (n > 0) {
            dst += n;
            size -= n;
        } else if (n == 0) {
            return false;
        } else if (errno != EINTR) {
            return false;
        }
    }
    return true;
}

QImage captureWorkspace(QString *error)
{
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) {
        *error = QStringLiteral("pipe2 failed: %1").arg(QString::fromLocal8Bit(strerror(errno)));
        return {};
    }

    QVariantMap options;
    options.insert(QStringLiteral("include-cursor"), false);
    options.insert(QStringLiteral("native-resolution"), true);

    QDBusMessage reply;
    {
        // QDBusUnixFileDescriptor dups the fd; both copies of the write end
        // must be closed here so a short read below fails instead of hanging.
        QDBusUnixFileDescriptor writeEnd(fds[1]);
        ::close(fds[1]);

        QDBusMessage call = QDBusMessage::createMethodCall(
            QStringLiteral("org.kde.KWin"),
            QStringLiteral("/org/kde/KWin/ScreenShot2"),
            QStringLiteral("org.kde.KWin.ScreenShot2"),
            QStringLiteral("CaptureWorkspace"));
        call << options << QVariant::fromValue(writeEnd);
        reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 10000);
    }

    if (reply.type() == QDBusMessage::ErrorMessage) {
        ::close(fds[0]);
        *error = reply.errorName() + QStringLiteral(": ") + reply.errorMessage();
        return {};
    }

    // The a{sv} reply arrives wrapped in a QDBusArgument, not as a QVariantMap.
    const QVariant first = reply.arguments().value(0);
    const QVariantMap info = first.canConvert<QDBusArgument>()
        ? qdbus_cast<QVariantMap>(first.value<QDBusArgument>())
        : first.toMap();
    const int width = info.value(QStringLiteral("width")).toInt();
    const int height = info.value(QStringLiteral("height")).toInt();
    const int stride = info.value(QStringLiteral("stride")).toInt();
    const auto format = QImage::Format(info.value(QStringLiteral("format")).toUInt());

    if (width <= 0 || height <= 0 || stride <= 0 || format == QImage::Format_Invalid) {
        ::close(fds[0]);
        *error = QStringLiteral("KWin returned no image (%1x%2)").arg(width).arg(height);
        return {};
    }

    // Read straight into the image instead of buffering a second copy.
    QImage image(width, height, format);
    bool ok = !image.isNull();
    if (ok && image.bytesPerLine() == stride) {
        ok = readFully(fds[0], image.bits(), qsizetype(stride) * height);
    } else {
        for (int y = 0; ok && y < height; ++y) {
            ok = readFully(fds[0], image.scanLine(y), stride);
        }
    }
    ::close(fds[0]);

    if (!ok) {
        *error = QStringLiteral("reading the screenshot from KWin failed");
        return {};
    }
    return image;
}

// ---------------------------------------------------------------------------
// Clipboard payload that encodes its PNG only when someone reads it.
//
// Setting the clipboard is instant, so the overlay closes the moment the mouse
// is released; the encoding (a few hundred ms for six monitors) happens when
// Klipper or a paste asks for the data, after which the raw pixels are freed
// and only the compressed PNG is kept.

class LazyPngMime : public QMimeData
{
public:
    explicit LazyPngMime(QImage image)
        : m_image(std::move(image))
        , m_fileName(QDateTime::currentDateTime().toString(QStringLiteral("'Screenshot_'yyyyMMdd_HHmmss'.png'")).toUtf8())
    {
    }

    QStringList formats() const override
    {
        return {
            QStringLiteral("image/png"),
            // Klipper skips images in its history unless this hint is present
            // (it is what Spectacle sends), so captures show up in the list.
            QStringLiteral("x-kde-force-image-copy"),
            // Dolphin pre-fills this name when the image is pasted into a folder.
            QStringLiteral("application/x-kde-suggestedfilename"),
        };
    }

    bool hasFormat(const QString &mimeType) const override { return formats().contains(mimeType); }

protected:
    QVariant retrieveData(const QString &mimeType, QMetaType) const override
    {
        if (mimeType == QLatin1String("image/png")) {
            return png();
        }
        if (mimeType == QLatin1String("application/x-kde-suggestedfilename")) {
            return m_fileName;
        }
        if (mimeType == QLatin1String("x-kde-force-image-copy")) {
            return QByteArray();
        }
        return {};
    }

private:
    QByteArray png() const
    {
        if (m_png.isEmpty() && !m_image.isNull()) {
            QBuffer buf(&m_png);
            buf.open(QIODevice::WriteOnly);
            m_image.save(&buf, "PNG", kPngQuality);
            m_image = QImage();
            malloc_trim(0);
        }
        return m_png;
    }

    mutable QImage m_image;     // raw pixels until the first read
    mutable QByteArray m_png;   // then only the PNG
    QByteArray m_fileName;
};

// ---------------------------------------------------------------------------
// Shared selection state across all monitor overlays

class Overlay;

struct Session {
    QImage shot;          // the whole workspace, in physical pixels
    QRect workspace;      // union of screen geometries, logical coordinates
    qreal scaleX = 1.0;   // physical pixels per logical pixel
    qreal scaleY = 1.0;
    QList<Overlay *> overlays;
    int lockFd = -1;
    QFont labelFont;

    bool dragging = false;
    QPoint anchor;        // logical global coordinates
    QPoint cursor;
    QRect lastDecor;      // area the selection + label covered at the last paint
    bool finished = false;

    Session() = default;
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;
    ~Session() { qDeleteAll(overlays); }

    // Dragging from x=0 to x=100 selects 100 pixels, not 101.
    QRect selection() const
    {
        return QRect(QPoint(qMin(anchor.x(), cursor.x()), qMin(anchor.y(), cursor.y())),
                     QSize(qAbs(cursor.x() - anchor.x()), qAbs(cursor.y() - anchor.y())));
    }

    QRectF toImageRectF(const QRectF &logical) const
    {
        const QRectF r = logical.translated(-workspace.topLeft());
        return QRectF(r.x() * scaleX, r.y() * scaleY, r.width() * scaleX, r.height() * scaleY);
    }

    QRect toImageRect(const QRect &logical) const
    {
        return toImageRectF(QRectF(logical)).toAlignedRect().intersected(shot.rect());
    }

    QString sizeLabel() const
    {
        const QRect px = toImageRect(selection());
        return QStringLiteral("%1 × %2").arg(px.width()).arg(px.height());
    }

    // Label box in global coordinates: above the selection, or inside it when
    // there is no room above.
    QRect labelRect(const QRect &screenGeometry) const
    {
        const QRect sel = selection();
        const QFontMetrics fm(labelFont);
        QRect box(0, 0, fm.horizontalAdvance(sizeLabel()) + 12, fm.height() + 6);
        box.moveBottomLeft(QPoint(sel.left(), sel.top() - 4));
        if (box.top() < screenGeometry.top()) {
            box.moveTopLeft(QPoint(sel.left() + 4, sel.top() + 4));
        }
        return box;
    }

    QRect screenOf(const QPoint &p) const;

    QRect decor() const
    {
        if (!dragging) {
            return {};
        }
        return (selection() | labelRect(screenOf(selection().topLeft()))).adjusted(-2, -2, 2, 2);
    }

    void selectionChanged();
    void finish(const QRect &logical);
    void cancel();
    void releaseLock();
};

// ---------------------------------------------------------------------------

class Overlay : public QRasterWindow
{
public:
    Overlay(Session *session, QScreen *screen)
        : m_session(session)
        , m_screen(screen)
        , m_geometry(screen->geometry())
    {
        setFlags(Qt::Window | Qt::FramelessWindowHint);
        setTitle(QStringLiteral("Clipwisp"));
        setCursor(Qt::CrossCursor);
        setScreen(screen);
        setGeometry(m_geometry);

        // Must happen before the window is shown.
        auto *layer = LayerShellQt::Window::get(this);
        // KWin maps the scope to a window type, and any name it does not know
        // becomes a normal window, which gets the "app opening" animation.
        // Panels use "dock", which KWin shows without any animation.
        layer->setScope(QStringLiteral("dock"));
        layer->setLayer(LayerShellQt::Window::LayerOverlay);  // above panels too
        layer->setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorBottom
                                                        | LayerShellQt::Window::AnchorLeft | LayerShellQt::Window::AnchorRight));
        layer->setExclusiveZone(-1);  // cover panels instead of avoiding them
        layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityExclusive);  // Esc always works
        layer->setScreen(screen);
    }

    QRect screenGeometry() const { return m_geometry; }

    // Repaint only the part of `global` that lies on this monitor.
    void updateGlobal(const QRegion &global)
    {
        const QRegion local = (global & m_geometry).translated(-m_geometry.topLeft());
        if (!local.isEmpty()) {
            update(local);
        }
    }

protected:
    QPoint toGlobal(const QPointF &local) const
    {
        // On Wayland a window does not know its own global position, but a
        // fullscreen overlay always sits exactly on its screen.
        return m_geometry.topLeft() + local.toPoint();
    }

    void paintEvent(QPaintEvent *e) override
    {
        QPainter p(this);
        const QRegion exposed = e->region();
        const QPoint origin = m_geometry.topLeft();

        // Frozen desktop, straight from the shared screenshot.
        p.setCompositionMode(QPainter::CompositionMode_Source);
        for (const QRect &r : exposed) {
            p.drawImage(QRectF(r), m_session->shot, m_session->toImageRectF(QRectF(r.translated(origin))));
        }
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);

        // Dim everything except the selection.
        QRect selLocal;
        if (m_session->dragging) {
            selLocal = m_session->selection().translated(-origin) & QRect(QPoint(), m_geometry.size());
        }
        for (const QRect &r : exposed - QRegion(selLocal)) {
            p.fillRect(r, kDim);
        }

        if (selLocal.isEmpty()) {
            return;
        }

        p.setPen(QPen(kAccent, 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(selLocal.adjusted(0, 0, -1, -1));

        // Size label: drawn by the overlay that holds the selection's top-left corner.
        if (!m_geometry.contains(m_session->selection().topLeft())) {
            return;
        }
        const QRect box = m_session->labelRect(m_geometry).translated(-origin);
        p.setPen(Qt::NoPen);
        p.setBrush(kLabelBg);
        p.setRenderHint(QPainter::Antialiasing);
        p.drawRoundedRect(box, 4, 4);
        p.setFont(m_session->labelFont);
        p.setPen(Qt::white);
        p.drawText(box, Qt::AlignCenter, m_session->sizeLabel());
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::RightButton) {
            m_session->cancel();
            return;
        }
        if (e->button() != Qt::LeftButton) {
            return;
        }
        m_session->dragging = true;
        m_session->anchor = m_session->cursor = toGlobal(e->position());
        m_session->selectionChanged();
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (!m_session->dragging) {
            return;
        }
        const QPoint pos = toGlobal(e->position());
        if (pos != m_session->cursor) {
            m_session->cursor = pos;
            m_session->selectionChanged();
        }
    }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() != Qt::LeftButton || !m_session->dragging) {
            return;
        }
        m_session->cursor = toGlobal(e->position());
        QRect sel = m_session->selection();
        if (sel.width() < kMinDrag && sel.height() < kMinDrag) {
            sel = m_geometry;  // plain click: whole monitor
        }
        m_session->finish(sel);
    }

    void keyPressEvent(QKeyEvent *e) override
    {
        if (e->key() == Qt::Key_Escape) {
            m_session->cancel();
        } else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
            m_session->finish(m_geometry);
        }
    }

private:
    Session *m_session;
    QScreen *m_screen;
    QRect m_geometry;
};

QRect Session::screenOf(const QPoint &p) const
{
    for (const Overlay *o : overlays) {
        if (o->screenGeometry().contains(p)) {
            return o->screenGeometry();
        }
    }
    return workspace;
}

void Session::selectionChanged()
{
    if (finished) {
        return;
    }
    const QRect now = decor();
    const QRegion dirty = QRegion(lastDecor) | QRegion(now);
    lastDecor = now;
    for (Overlay *o : std::as_const(overlays)) {
        o->updateGlobal(dirty);
    }
}

void Session::releaseLock()
{
    if (lockFd >= 0) {
        ::close(lockFd);
        lockFd = -1;
    }
}

void Session::cancel()
{
    if (finished) {
        return;
    }
    finished = true;
    QGuiApplication::exit(0);
}

void Session::finish(const QRect &logical)
{
    if (finished) {
        return;  // e.g. Enter pressed while the mouse button is released
    }

    // Screen pixels are opaque: dropping the alpha channel makes the PNG
    // smaller and faster to write (and the raw copy a quarter smaller).
    QImage crop = shot.copy(toImageRect(logical)).convertToFormat(QImage::Format_RGB888);
    if (crop.isNull()) {
        cancel();
        return;
    }
    finished = true;
    auto *mime = new LazyPngMime(std::move(crop));

    // Wayland only accepts a new selection from the client that has focus, so
    // set it while the overlays are still on screen.
    QClipboard *clipboard = QGuiApplication::clipboard();
    clipboard->setMimeData(mime, QClipboard::Clipboard);

    // Drop everything the overlay needed: windows (and their buffers), the
    // screenshot, and hand the freed heap back to the system.
    // (deleteLater: we are inside one of these windows' mouse handlers.)
    for (Overlay *o : std::as_const(overlays)) {
        o->hide();
        o->deleteLater();
    }
    overlays.clear();
    shot = QImage();
    QTimer::singleShot(200, [] { malloc_trim(0); });

    // The overlay is gone, so the next shortcut press may start a new one.
    releaseLock();

    // Stay alive so the clipboard keeps its contents; leave as soon as
    // another copy replaces ours.
    QTimer::singleShot(300, clipboard, [clipboard] {
        QObject::connect(clipboard, &QClipboard::dataChanged, qApp, [] { QGuiApplication::exit(0); });
    });
}

// Only one overlay at a time: a second press of the shortcut while one is up
// would otherwise screenshot the overlay itself.
int acquireLock()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty()) {
        dir = QDir::tempPath();
    }
    const QByteArray path = QDir(dir).filePath(QStringLiteral("clipwisp.lock")).toLocal8Bit();
    const int fd = ::open(path.constData(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        return -2;  // cannot lock; just carry on
    }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

void setDefaultEnv(const char *name, const char *value)
{
    if (qEnvironmentVariableIsEmpty(name)) {
        qputenv(name, value);
    }
}

} // namespace

int main(int argc, char **argv)
{
    // Big buffers (the screenshot, PNG encoding) go to mmap so freeing them
    // returns the memory to the system right away instead of bloating the heap.
    mallopt(M_MMAP_THRESHOLD, 256 * 1024);

    // Skip KDE's platform theme (pulls in KIO, Solid, icon themes, colour
    // schemes) and EGL (loads the GPU drivers and LLVM). Clipwisp draws plain
    // pixels and needs neither.
    setDefaultEnv("QT_QPA_PLATFORMTHEME", "generic");
    setDefaultEnv("QT_WAYLAND_CLIENT_BUFFER_INTEGRATION", "none");
    setDefaultEnv("QT_XCB_GL_INTEGRATION", "none");

    // Take the lock before anything else: a second press while an overlay
    // is up should cost next to nothing.
    const int lockFd = acquireLock();
    if (lockFd == -1) {
        return 0;
    }

    QElapsedTimer clock;
    clock.start();

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("clipwisp"));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("Clipwisp"));
    QGuiApplication::setDesktopFileName(QStringLiteral("clipwisp"));
    QGuiApplication::setQuitOnLastWindowClosed(false);
    const qint64 tApp = clock.elapsed();

    Session session;
    session.lockFd = lockFd;

    QString error;
    session.shot = captureWorkspace(&error);
    if (session.shot.isNull()) {
        std::fprintf(stderr, "clipwisp: %s\n", qPrintable(error));
        return 1;
    }
    const qint64 tShot = clock.elapsed();

    for (QScreen *s : QGuiApplication::screens()) {
        session.workspace |= s->geometry();
    }
    if (session.workspace.isEmpty()) {
        std::fprintf(stderr, "clipwisp: no screens\n");
        return 1;
    }
    session.scaleX = qreal(session.shot.width()) / session.workspace.width();
    session.scaleY = qreal(session.shot.height()) / session.workspace.height();
    session.labelFont = QGuiApplication::font();

    for (QScreen *s : QGuiApplication::screens()) {
        auto *o = new Overlay(&session, s);
        session.overlays.append(o);
        o->show();
    }

    // The frozen image no longer matches the screens if one is plugged in,
    // unplugged or rearranged mid-selection: bail out instead of misplacing it.
    const auto screensChanged = [&session] {
        if (!session.overlays.isEmpty()) {
            session.cancel();
        }
    };
    QObject::connect(&app, &QGuiApplication::screenAdded, &app, screensChanged);
    QObject::connect(&app, &QGuiApplication::screenRemoved, &app, screensChanged);
    for (QScreen *s : QGuiApplication::screens()) {
        QObject::connect(s, &QScreen::geometryChanged, &app, screensChanged);
    }

#ifdef CLIPWISP_TEST_HOOKS
    // Debug builds only (cmake -DCLIPWISP_TEST_HOOKS=ON): drive a capture
    // without a mouse so leak checks and timings can run unattended.
    std::fprintf(stderr, "clipwisp-test: app %lld ms, capture %lld ms (%dx%d, format %d)\n",
                 tApp, tShot - tApp, session.shot.width(), session.shot.height(), int(session.shot.format()));
    const QByteArray select = qgetenv("CLIPWISP_TEST_SELECT");  // "x,y,w,h" or "cancel"
    const int exitAfter = qEnvironmentVariableIntValue("CLIPWISP_TEST_EXIT_AFTER_MS");
    if (!select.isEmpty()) {
        QTimer::singleShot(700, &app, [&session, select, exitAfter] {
            if (select == "cancel") {
                session.cancel();
                return;
            }
            const QList<QByteArray> v = select.split(',');
            QElapsedTimer t;
            t.start();
            session.finish(QRect(v.value(0).toInt(), v.value(1).toInt(), v.value(2).toInt(), v.value(3).toInt()));
            std::fprintf(stderr, "clipwisp-test: finish %lld ms\n", t.elapsed());
            if (exitAfter > 0) {
                QTimer::singleShot(exitAfter, qApp, [] { QGuiApplication::exit(0); });
            }
        });
    }
#else
    Q_UNUSED(tApp)
    Q_UNUSED(tShot)
#endif

    return app.exec();
}
