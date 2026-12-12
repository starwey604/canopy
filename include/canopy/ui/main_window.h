#pragma once

#include <gtkmm/applicationwindow.h>
#include <gtkmm/cssprovider.h>

namespace canopy::ui {

class MainWindow final : public Gtk::ApplicationWindow {
public:
    MainWindow();
    ~MainWindow() override;

private:
    void update_theme();

    Glib::RefPtr<Gtk::CssProvider> css_ = Gtk::CssProvider::create();
};

} // namespace canopy::ui
