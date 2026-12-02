#include "mainwindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    QCoreApplication::setOrganizationName("LuckyKernel");
    QCoreApplication::setApplicationName("LuckyKernel");
    MainWindow w;
    w.show();
    return QApplication::exec();
}
