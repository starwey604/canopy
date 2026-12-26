#include "canopy/ui/mode_segmented_bar.h"
#include <string>

namespace canopy::ui {
ModeSegmentedBar::ModeSegmentedBar(std::initializer_list<std::string_view> labels)
    : Gtk::Box(Gtk::Orientation::HORIZONTAL) {
    add_css_class("canopy-modes");
    set_valign(Gtk::Align::CENTER);
    for (auto label : labels) {
        int i = static_cast<int>(buttons_.size());
        auto* button = Gtk::make_managed<Gtk::ToggleButton>(std::string(label));
        if (i == 0)
            button->set_active(true);
        else
            button->set_group(*buttons_.front());
        buttons_.push_back(button);
        append(*button);
        button->signal_toggled().connect([this, button, i] {
            if (!syncing_ && button->get_active()) {
                active_ = i;
                selected.emit(i);
            }
        });
    }
}
void ModeSegmentedBar::set_active_index(int index) {
    if (index < 0 || size_t(index) >= buttons_.size() || active_ == index)
        return;
    syncing_ = true;
    active_ = index;
    buttons_[index]->set_active(true);
    syncing_ = false;
}
void ModeSegmentedBar::set_item_sensitive(int index, bool sensitive) {
    buttons_.at(index)->set_sensitive(sensitive);
}
void ModeSegmentedBar::set_item_tooltip(int index, const Glib::ustring& tip) {
    buttons_.at(index)->set_tooltip_text(tip);
}
void ModeSegmentedBar::set_item_label(int index, const Glib::ustring& label) {
    buttons_.at(index)->set_label(label);
}
} // namespace canopy::ui
