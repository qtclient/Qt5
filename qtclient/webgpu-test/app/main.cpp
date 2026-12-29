#include <QtQuick>
#include <rhi/qrhi.h>
#include <emscripten.h>
#include <emscripten/console.h>

EM_JS(void, post, (const char *name, const void *data, int size, int w, int h), {
    const pixels = new Uint8Array(HEAPU8.subarray(data, data + size)).slice();
    fetch('/save/' + UTF8ToString(name) + '.' + w + 'x' + h + '.' + window.tag, { method: 'POST', body: pixels })
        .then(() => console.log('DONE'));
});

// "a": a small pixelated disc, others: a large one.
struct Pictures : QQuickImageProvider
{
    Pictures() : QQuickImageProvider(Image) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &) override
    {
        const int n = id == "a" ? 32 : 256;
        QImage image(n, n, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                const bool inside = (x - n / 2) * (x - n / 2) + (y - n / 2) * (y - n / 2) < n * n / 4;
                image.setPixel(x, y, inside ? qRgb(x * 255 / n, y * 255 / n, ((x / 4) ^ (y / 4)) & 1 ? 200 : 40) : 0);
            }
        }
        if (size)
            *size = image.size();
        return image;
    }
};

int main(int argc, char **argv)
{
    qputenv("QSG_INFO", "1");
    QGuiApplication app(argc, argv);
    QQmlApplicationEngine engine;
    engine.addImageProvider("test", new Pictures);
    engine.load(QUrl("qrc:/Main.qml"));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!window) {
        emscripten_console_log("DONE no window");
        return 1;
    }
    static int frames = 0;
    QObject::connect(window, &QQuickWindow::frameSwapped, window, [window] { if (++frames < 6) window->update(); });
    QTimer::singleShot(4000, window, [window] {
        const QImage picture = window->grabWindow().convertToFormat(QImage::Format_RGBA8888);
        qInfo("backend %s frames %d", window->rhi() ? window->rhi()->backendName() : "?", frames);
        post("window", picture.constBits(), int(picture.sizeInBytes()), picture.width(), picture.height());
    });
    return app.exec();
}
