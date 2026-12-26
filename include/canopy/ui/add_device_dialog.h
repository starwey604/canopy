#pragma once
#include "canopy/ui/device_ui.h"
#include <gtkmm/flowbox.h>
#include <gtkmm/label.h>
#include <gtkmm/searchentry.h>
#include <gtkmm/togglebutton.h>

namespace canopy::ui {
std::vector<DeviceBrandMeta> build_brand_catalog(const DeviceUiRegistry& registry);

class AddDeviceCatalogView final : public Gtk::Box {
  public:
    using SelectBrand = std::function<void(std::string_view)>;
    AddDeviceCatalogView(const DeviceUiRegistry& registry, SelectBrand on_select);
    void focus_initial() { search_.grab_focus(); }

  private:
    struct BrandCatalogEntry {
        Gtk::Button* tile;
        Glib::ustring keywords;
        bool available;
    };
    void filter();
    Gtk::SearchEntry search_;
    Gtk::ToggleButton only_available_{"仅看可用"};
    Gtk::Label summary_, empty_{"未找到匹配的电机品牌"};
    Gtk::FlowBox grid_;
    std::vector<BrandCatalogEntry> entries_;
};
} // namespace canopy::ui
