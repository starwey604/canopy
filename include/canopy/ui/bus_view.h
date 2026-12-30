#pragma once
#include "canopy/session.h"
#include "canopy/ui/app_settings.h"
#include <giomm/liststore.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/columnview.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/label.h>
#include <gtkmm/paned.h>
#include <gtkmm/popovermenu.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/searchentry.h>
#include <gtkmm/singleselection.h>
#include <gtkmm/stack.h>
#include <gtkmm/togglebutton.h>
#include <deque>

namespace canopy::ui {
class TxPane;
class FrameItem;
struct BusViewHooks {
    std::function<void(const CanFrame&)> bind;         // "绑定为设备…"
    std::function<void(const std::string&)> connect_to; // one-click connect from the empty state
    std::function<void()> open_connect;                 // open the connection popover
    std::function<void()> rescan;
};
class BusView final : public Gtk::Box {
public:
    BusView(CanopySession&, AppSettings&, BusViewHooks);
    ~BusView() override;
    void update(const SessionSnapshot&);
    void set_adapters(const std::vector<AdapterDescriptor>&, const std::optional<ConnectionPreset>& last);
    void focus_search();
    void toggle_pause();
    void clear();
    void toggle_detail();
    void export_trace();

private:
    using Item = Glib::RefPtr<FrameItem>;
    void make_columns();
    void fit_columns();
    void context(double x, double y);
    void inspect();
    void aggregate(const SessionSnapshot&);
    void trace(const SessionSnapshot&);
    void refilter();
    bool matches(const Item&) const;
    void exported(const Glib::RefPtr<Gio::AsyncResult>&);
    CanopySession& session_;
    BusViewHooks hooks_;
    Gtk::Paned split_{Gtk::Orientation::VERTICAL}, top_;
    Gtk::ToggleButton aggregate_{"按 ID"}, stream_{"时间流"}, pause_, detail_;
    Gtk::SearchEntry search_;
    Gtk::Button clear_;
    Gtk::Label cached_, notice_, empty_, metadata_, grid_, decoded_;
    sigc::connection notice_timer_;
    Gtk::Stack empty_state_;
    Gtk::Box adapter_list_{Gtk::Orientation::VERTICAL, 0};
    Gtk::Label no_adapter_;
    std::vector<std::string> adapter_ids_;
    Gtk::ScrolledWindow inspector_, scroll_;
    Glib::RefPtr<Gio::ListStore<FrameItem>> model_;
    Glib::RefPtr<Gtk::SingleSelection> selection_;
    Gtk::ColumnView table_;
    Gtk::PopoverMenu menu_;
    Glib::RefPtr<Gtk::FileDialog> export_dialog_;
    CanFrame context_frame_;
    TxPane* tx_;
    std::deque<Item> items_;
    Glib::ustring filter_;
    uint64_t epoch_{}, cursor_{}, frozen_{};
    bool connected_{};
};
} // namespace canopy::ui
