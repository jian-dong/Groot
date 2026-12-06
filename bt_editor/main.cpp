#include <QCommandLineParser>
#include <QFileInfo>
#include <QApplication>
#include <QDialog>
#include <QIcon>
#include <nodes/NodeStyle>
#include <nodes/FlowViewStyle>
#include <nodes/ConnectionStyle>
#include <nodes/DataModelRegistry>

#include "mainwindow.h"
#include "XML_utilities.hpp"
#include "startup_dialog.h"
#include "models/RootNodeModel.hpp"

using QtNodes::DataModelRegistry;
using QtNodes::FlowViewStyle;
using QtNodes::NodeStyle;
using QtNodes::ConnectionStyle;

int
main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName("Behavior Tree Workbench");
    app.setApplicationVersion(WORKBENCH_VERSION);
    app.setDesktopFileName("bt-workbench");
    app.setWindowIcon(QIcon(":/icons/svg/workbench.svg"));
    app.setOrganizationName("Behavior Tree Workbench");

    qRegisterMetaType<AbsBehaviorTree>();

    QCommandLineParser parser;
    parser.setApplicationDescription("Edit, monitor, debug, and replay behavior trees");
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption test_option(QStringList() << "t" << "test",
                                   "Load dummy data");
    parser.addOption(test_option);

    QCommandLineOption mode_option(QStringList() << "mode",
                                   "Start in one of these modes: [editor,monitor,replay]",
                                   "mode");
    parser.addOption(mode_option);

    QCommandLineOption address_option(QStringList() << "address",
                                      "Address to connect to (defaults to localhost)",
                                      "address");
    parser.addOption(address_option);
    QCommandLineOption pub_port_option(QStringList() << "publisher_port",
                                       "Select the legacy v3 protocol with this publisher port",
                                       "publisher_port");
    parser.addOption(pub_port_option);
    QCommandLineOption srv_port_option(QStringList() << "server_port",
                                       "Server port number (defaults to 1667)",
                                       "server_port");
    parser.addOption(srv_port_option);
    QCommandLineOption autoconnect_option(QStringList() << "autoconnect",
                                          "Autoconnect to monitor");
    parser.addOption(autoconnect_option);

    QCommandLineOption file_option(QStringList() << "f" << "file",
                                   "Open a BehaviorTree XML, project, or execution log",
                                   "path");
    parser.addOption(file_option);
    parser.addPositionalArgument("path", "Open a BehaviorTree XML, project, or execution log", "[path]");

    QCommandLineOption output_svg_option(QStringList() << "output-svg",
                                         "Save the input file to an svg",
                                         "output.svg");
    parser.addOption(output_svg_option);

    parser.process( app );
    const auto paths = parser.positionalArguments();
    if (paths.size() > 1 || (paths.size() == 1 && parser.isSet(file_option)))
    {
        std::cerr << "Provide one input file." << std::endl;
        return 1;
    }
    const auto path = parser.isSet(file_option) ? parser.value(file_option) : paths.value(0);

    QFile styleFile( ":/stylesheet.qss" );
    styleFile.open( QFile::ReadOnly );
    QString style( styleFile.readAll() );
    app.setStyleSheet( style );

    if( parser.isSet(test_option) )
    {
        MainWindow win( GraphicMode::EDITOR );
        QFile sample(":/crossdoor_with_subtree.xml");
        QString error;
        if (!sample.open(QIODevice::ReadOnly) ||
            !win.loadFromXML(QString::fromUtf8(sample.readAll()), &error))
        {
            std::cerr << (error.isEmpty() ? sample.errorString() : error).toStdString() << std::endl;
            return 1;
        }
        win.show();
        return app.exec();
    }
    else{
        auto mode = GraphicMode::EDITOR;

        if( parser.isSet(mode_option) )
        {
            QString opt_mode = parser.value(mode_option);
            if( opt_mode == "editor")
            {
                mode = GraphicMode::EDITOR;
            }
            else if( opt_mode == "monitor")
            {
                mode = GraphicMode::MONITOR;
            }
            else if( opt_mode == "replay")
            {
                mode = GraphicMode::REPLAY;
            }
            else{
                std::cout << "wrong mode passed to --mode. Use on of these: editor / monitor /replay"
                          << std::endl;
                return 1;
            }
        }
        else if (!path.isEmpty())
        {
            const auto extension = QFileInfo(path).suffix().toLower();
            if (QStringList{"btlog", "fbl", "btdb", "db3", "sqlite", "sqlite3"}.contains(extension))
            {
                mode = GraphicMode::REPLAY;
            }
        }
        else if (parser.isSet(autoconnect_option))
        {
            mode = GraphicMode::MONITOR;
        }
        else{
            StartupDialog dialog;
            dialog.setWindowFlags( Qt::FramelessWindowHint );
            if(dialog.exec() != QDialog::Accepted)
            {
                return 0;
            }
            mode = dialog.getGraphicMode();
        }

#ifndef ZMQ_FOUND
        if (mode == GraphicMode::MONITOR)
        {
            std::cerr << "This build does not include live monitoring." << std::endl;
            return 1;
        }
#endif
        if (parser.isSet(output_svg_option) && (path.isEmpty() || mode != GraphicMode::EDITOR))
        {
            std::cerr << "--output-svg requires a BehaviorTree XML or project." << std::endl;
            return 1;
        }

        // Get the monitor options.
        const QString monitor_address = parser.value(address_option);
        const QString monitor_pub_port = parser.value(pub_port_option);
        const QString monitor_srv_port = parser.value(srv_port_option);
        const bool monitor_autoconnect = parser.isSet(autoconnect_option);

        // Start the main application.
        MainWindow win( mode, monitor_address, monitor_pub_port,
                        monitor_srv_port, monitor_autoconnect );

        if (!path.isEmpty())
        {
            QString error;
            const bool opened = mode == GraphicMode::EDITOR ? win.loadTreeFile(path, &error) :
                                mode == GraphicMode::REPLAY ? win.loadReplayFile(path, &error) : false;
            if (mode == GraphicMode::MONITOR)
            {
                error = "Connect to an executor to open a tree in monitor mode.";
            }
            if (!opened && !error.isEmpty())
            {
                std::cerr << error.toStdString() << std::endl;
                return 1;
            }
        }


        if( parser.isSet(output_svg_option) )
        {
            QString svgFile = parser.value(output_svg_option);

            if (!win.currentTabInfo() || !win.currentTabInfo()->saveSvgFile(svgFile))
            {
                std::cerr << "Could not write " << svgFile.toStdString() << std::endl;
                return 1;
            }
            return 0;
        }

        win.show();
        return app.exec();
    }
}
