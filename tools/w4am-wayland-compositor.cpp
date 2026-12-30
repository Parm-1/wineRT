/* Offscreen compositor for the packaged Wayland startup test.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <QGuiApplication>
#include <QTimer>
#include <QWaylandCompositor>
#include <QWaylandOutput>
#include <QWaylandOutputMode>
#include <QWaylandSurface>
#include <QWaylandView>
#include <QWaylandViewporter>
#include <QWaylandXdgShell>
#include <QWindow>
#include <cstdio>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QWaylandCompositor compositor;
    QWaylandXdgShell shell(&compositor);
    QWaylandViewporter viewporter(&compositor);
    QWaylandOutputMode mode(QSize(1024, 768), 60000);
    QWindow window;
    QTimer frame;

    compositor.setSocketName("wayland-test");
    compositor.create();
    window.resize(mode.size());
    QWaylandOutput output(&compositor, &window);
    output.addMode(mode, true);
    output.setCurrentMode(mode);
    compositor.setDefaultOutput(&output);

    QObject::connect(&compositor, &QWaylandCompositor::surfaceCreated, [&](QWaylandSurface *surface)
    {
        auto view = new QWaylandView(nullptr, surface);
        view->setOutput(&output);
        view->setSurface(surface);
        QObject::connect(&frame, &QTimer::timeout, view, [surface, view]()
        {
            surface->frameStarted();
            view->advance();
            surface->sendFrameCallbacks();
        });
    });
    QObject::connect(&shell, &QWaylandXdgShell::toplevelCreated,
                     [](QWaylandXdgToplevel *toplevel, QWaylandXdgSurface *xdg)
    {
        auto surface = xdg->surface();
        toplevel->sendConfigure(QSize(0, 0), QList<QWaylandXdgToplevel::State>{});
        QObject::connect(surface, &QWaylandSurface::hasContentChanged, toplevel, [surface, toplevel]()
        {
            if (!surface->hasContent()) return;
            std::puts("Toplevel received a buffer.");
            std::fflush(stdout);
            toplevel->sendClose();
        });
    });
    frame.start(16);
    return app.exec();
}
