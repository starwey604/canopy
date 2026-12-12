#include "canopy/ui/main_window.h"

#include <gtkmm/application.h>

int main(int argc, char** argv) {
    auto app = Gtk::Application::create("org.wispcan.canopy");
    return app->make_window_and_run<canopy::ui::MainWindow>(argc, argv);
}
