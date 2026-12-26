#include "canopy/ui/add_device_dialog.h"
#include "widgets.h"
#include <gtkmm/overlay.h>
#include <gtkmm/picture.h>
#include <gtkmm/scrolledwindow.h>
#include <gio/gio.h>

namespace canopy::ui {
std::vector<DeviceBrandMeta> build_brand_catalog(const DeviceUiRegistry& registry) {
    std::vector<DeviceBrandMeta> result;
    for (auto& plugin : registry.plugins()) {
        auto& meta = result.emplace_back(plugin->brand_meta());
        meta.available = true;
    }
    auto planned = [&](std::string id, std::string name, std::string subtitle, std::string protocol,
                       std::string monogram) {
        if (!registry.find(id))
            result.push_back({id, name, subtitle, protocol, "/org/wispcan/canopy/brands/" + id + ".png",
                              "canopy-motor-symbolic", monogram, false});
    };
    planned("cybergear", "小米 CyberGear", "微电机 · 运控模式", "CAN 2.0 Ext", "CG");
    planned("lingkong", "翎控 LingKong", "LK / MG / MF 系列", "CAN 2.0", "LK");
    planned("odrive", "ODrive", "CANSimple 伺服驱动", "CAN / CAN FD", "OD");
    planned("cubemars", "CubeMars", "AK 系列准直驱", "CAN 2.0", "CM");
    planned("moteus", "mjbots moteus", "高频无刷伺服", "CAN FD", "MJ");
    planned("vesc", "VESC", "开源 FOC 电调", "CAN 2.0 Ext", "VESC");
    return result;
}

namespace {
Gtk::Widget& brand_media(const DeviceBrandMeta& meta) {
    auto& media = *Gtk::make_managed<Gtk::Overlay>();
    media.add_css_class("canopy-brand-media");
    media.set_size_request(-1, 78);
    const auto& path = meta.image_resource;
    bool resource = !path.empty() && g_resources_get_info(path.c_str(), G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr,
                                                          nullptr, nullptr);
    if (resource || (!path.empty() && g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR))) {
        auto& image = *Gtk::make_managed<Gtk::Picture>();
        if (resource)
            image.set_resource(path);
        else
            image.set_filename(path);
        image.set_content_fit(Gtk::ContentFit::CONTAIN);
        image.set_can_shrink(true);
        // A photo's intrinsic size must not change the number of columns.
        media.set_child(box());
        media.add_overlay(image);
    } else {
        auto& emblem = box(6);
        emblem.set_halign(Gtk::Align::CENTER);
        emblem.set_valign(Gtk::Align::CENTER);
        emblem.set_margin_top(16);
        auto& motor = icon("motor", 20);
        if (!meta.icon_name.empty())
            motor.set_from_icon_name(meta.icon_name);
        motor.add_css_class("canopy-muted");
        emblem.append(motor);
        emblem.append(label(meta.monogram, "canopy-brand-monogram"));
        media.set_child(emblem);
    }
    auto& badge =
        label(meta.available ? "可用" : "敬请期待", meta.available ? "canopy-pill-ok" : "canopy-pill-idle");
    badge.set_halign(Gtk::Align::END);
    badge.set_valign(Gtk::Align::START);
    badge.set_margin(6);
    media.add_overlay(badge);
    return media;
}
Gtk::Button& brand_tile(const DeviceBrandMeta& meta) {
    auto& tile = *Gtk::make_managed<Gtk::Button>();
    tile.set_name("brand-tile-" + meta.family_id);
    tile.add_css_class("canopy-brand-tile");
    tile.add_css_class(meta.available ? "canopy-brand-active" : "canopy-brand-soon");
    tile.set_sensitive(meta.available);
    tile.set_tooltip_text(meta.available ? meta.subtitle : "协议支持开发中，敬请期待");
    auto& content = box(6, Gtk::Orientation::VERTICAL);
    content.append(brand_media(meta));
    auto& name = label(meta.display_name, "canopy-brand-name");
    auto& description = label(meta.subtitle, "canopy-muted");
    description.add_css_class("canopy-small");
    for (auto* line : {&name, &description}) {
        line->set_max_width_chars(13);
        line->set_ellipsize(Pango::EllipsizeMode::END);
        content.append(*line);
    }
    auto& protocol = label(meta.protocol_tag, "canopy-brand-proto");
    protocol.add_css_class("canopy-mono");
    protocol.set_halign(Gtk::Align::START);
    content.append(protocol);
    tile.set_child(content);
    return tile;
}
} // namespace

AddDeviceCatalogView::AddDeviceCatalogView(const DeviceUiRegistry& registry, SelectBrand on_select)
    : Gtk::Box(Gtk::Orientation::VERTICAL, 14) {
    auto& controls = box(10);
    search_.set_name("brand-search");
    search_.add_css_class("canopy-catalog-search");
    search_.set_placeholder_text("搜索品牌、型号或协议（如 Damiao、DJI、CAN FD）");
    search_.set_hexpand(true);
    summary_.add_css_class("canopy-muted");
    summary_.add_css_class("canopy-small");
    controls.append(search_);
    controls.append(only_available_);
    controls.append(summary_);
    append(controls);

    auto& scroll = *Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroll.set_vexpand(true);
    scroll.set_min_content_height(352);
    scroll.set_max_content_height(440);
    scroll.set_propagate_natural_height(true);
    grid_.set_name("brand-grid");
    grid_.add_css_class("canopy-brand-grid");
    grid_.set_selection_mode(Gtk::SelectionMode::NONE);
    grid_.set_homogeneous(true);
    grid_.set_max_children_per_line(4);
    grid_.set_min_children_per_line(2);
    grid_.set_column_spacing(12);
    grid_.set_row_spacing(12);
    grid_.set_valign(Gtk::Align::START);
    auto& results = *Gtk::make_managed<Gtk::Overlay>();
    results.set_child(grid_);
    empty_.add_css_class("canopy-muted");
    results.add_overlay(empty_);
    scroll.set_child(results);
    append(scroll);

    for (const auto& meta : build_brand_catalog(registry)) {
        auto& tile = brand_tile(meta);
        if (meta.available)
            tile.signal_clicked().connect([on_select, id = meta.family_id] { on_select(id); });
        grid_.append(tile);
        Glib::ustring terms = meta.family_id + " " + meta.display_name + " " + meta.monogram + " " +
                              meta.subtitle + " " + meta.protocol_tag;
        entries_.push_back({&tile, terms.casefold(), meta.available});
    }
    search_.signal_changed().connect(sigc::mem_fun(*this, &AddDeviceCatalogView::filter));
    only_available_.signal_toggled().connect(sigc::mem_fun(*this, &AddDeviceCatalogView::filter));
    filter();
}
void AddDeviceCatalogView::filter() {
    auto query = search_.get_text().casefold();
    int available = 0, planned = 0;
    for (const auto& entry : entries_) {
        bool show = (!only_available_.get_active() || entry.available) &&
                    entry.keywords.find(query) != Glib::ustring::npos;
        entry.tile->set_visible(show);
        entry.tile->get_parent()->set_visible(show);
        if (show)
            ++(entry.available ? available : planned);
    }
    empty_.set_visible(available + planned == 0);
    summary_.set_text(std::format("{} 个可用 · {} 个规划中", available, planned));
}
} // namespace canopy::ui
