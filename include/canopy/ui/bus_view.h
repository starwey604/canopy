#pragma once
#include "canopy/session.h"
#include <giomm/liststore.h>
#include <gtkmm/box.h>
#include <gtkmm/columnview.h>
#include <gtkmm/label.h>
#include <gtkmm/paned.h>
#include <gtkmm/popovermenu.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/searchentry.h>
#include <gtkmm/singleselection.h>
#include <gtkmm/togglebutton.h>
#include <deque>

namespace canopy::ui {
class TxPane;
class FrameItem;
class BusView final : public Gtk::Box {
public:
    BusView(CanopySession&, std::function<void(const CanFrame&)> bind);
    ~BusView() override;
    void set_compact(bool);
    void update(const SessionSnapshot&);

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
    CanopySession& session_;
    Gtk::Paned split_{Gtk::Orientation::VERTICAL}, top_;
    Gtk::ToggleButton aggregate_{"ID 聚合"}, stream_{"时间流"}, pause_{"暂停显示"}, detail_{"详情"};
    Gtk::SearchEntry search_;
    Gtk::Button clear_{"清空"};
    Gtk::Label cached_, empty_, metadata_, grid_, decoded_;
    Gtk::Box empty_state_{Gtk::Orientation::VERTICAL, 7};
    bool compact_{};
    Gtk::ScrolledWindow inspector_, scroll_;
    Glib::RefPtr<Gio::ListStore<FrameItem>> model_;
    Glib::RefPtr<Gtk::SingleSelection> selection_;
    Gtk::ColumnView table_;
    Gtk::PopoverMenu menu_;
    CanFrame context_frame_;
    TxPane* tx_;
    std::deque<Item> items_;
    Glib::ustring filter_;
    uint64_t epoch_{}, cursor_{}, frozen_{};
};
} // namespace canopy::ui
