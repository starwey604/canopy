#include "canopy/ui/main_window.h"
#include <glibmm/miscutils.h>

#include <gtkmm/application.h>

int main(int argc, char** argv) {
    Glib::set_application_name("Canopy");
    auto app = Gtk::Application::create("org.wispcan.canopy");
    return app->make_window_and_run<canopy::ui::MainWindow>(argc, argv);
}
