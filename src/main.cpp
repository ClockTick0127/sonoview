#include "viewer.h"

#include <QApplication>
#include <QMainWindow>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QMainWindow window;
    sonoview::configureViewer(window, app.arguments().value(1));
    window.show();
    return app.exec();
}
