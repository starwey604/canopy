#pragma once
#include <gtkmm/box.h>
#include <gtkmm/togglebutton.h>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace canopy::ui {

// 4-button (or N-button) segmented toggle bar styled with `.canopy-modes`.
// Guarantees programmatic `set_active_index()` never emits `selected`.
class ModeSegmentedBar final : public Gtk::Box {
  public:
    explicit ModeSegmentedBar(std::initializer_list<std::string_view> labels);

    void set_active_index(int index);
    int active_index() const noexcept { return active_; }
    void set_item_sensitive(int index, bool sensitive);
    void set_item_tooltip(int index, const Glib::ustring& tip);
    void set_item_label(int index, const Glib::ustring& label);

    sigc::signal<void(int)> selected;

  private:
    std::vector<Gtk::ToggleButton*> buttons_;
    int active_{0};
    bool syncing_{false};
};

} // namespace canopy::ui
