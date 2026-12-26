#include "canopy/ui/modal_dialog.h"
#include <gdkmm/frameclock.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/settings.h>
#include <gtkmm/snapshot.h>
#include <gtk/gtk.h>
#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace canopy::ui {
BlurContainer::BlurContainer(Gtk::Orientation orientation, int spacing)
    : Glib::ObjectBase("CanopyBlurContainer"), Gtk::Box(orientation, spacing) {
    set_overflow(Gtk::Overflow::HIDDEN);
}
void BlurContainer::set_blur_radius(double radius) {
    radius = std::clamp(radius, 0., 24.);
    if (radius_ == radius)
        return;
    radius_ = radius;
    if (blur_enabled_)
        queue_draw();
}
void BlurContainer::set_blur_enabled(bool enabled) {
    if (std::exchange(blur_enabled_, enabled) != enabled)
        queue_draw();
}
void BlurContainer::snapshot_vfunc(const Glib::RefPtr<Gtk::Snapshot>& snapshot) {
    bool blur = blur_enabled_ && radius_ > .05;
    if (blur)
        snapshot->push_blur(radius_);
    Gtk::Box::snapshot_vfunc(snapshot);
    if (blur)
        snapshot->pop();
}

ModalDialogHost::ModalDialogHost() {
    set_name("modal-host");
    set_child(content_blur_);
    signal_realize().connect([this] {
        auto display = get_display();
        content_blur_.set_blur_enabled(!display || G_OBJECT_TYPE_NAME(display->gobj()) !=
                                                       std::string_view("GdkBroadwayDisplay"));
    });
    scrim_layer_.set_name("modal-scrim");
    scrim_layer_.add_css_class("canopy-modal-scrim");
    scrim_layer_.hide();
    add_overlay(scrim_layer_);
    dialog_frame_.set_name("modal-dialog");
    dialog_frame_.add_css_class("canopy-modal-dialog");
    dialog_frame_.add_css_class("canopy-surface");
    dialog_frame_.set_vexpand(true);
    dialog_frame_.set_halign(Gtk::Align::CENTER);
    dialog_frame_.set_valign(Gtk::Align::CENTER);
    scrim_layer_.append(dialog_frame_);

    header_bar_.add_css_class("canopy-modal-header");
    back_btn_.set_valign(Gtk::Align::CENTER);
    back_btn_.signal_clicked().connect([this] { pop(); });
    header_bar_.append(back_btn_);
    title_label_.add_css_class("canopy-modal-title");
    subtitle_label_.add_css_class("canopy-muted");
    for (auto* label : {&title_label_, &subtitle_label_}) {
        label->set_xalign(0);
        label->set_ellipsize(Pango::EllipsizeMode::END);
        title_box_.append(*label);
    }
    title_box_.set_hexpand(true);
    header_bar_.append(title_box_);
    close_btn_.add_css_class("canopy-modal-close");
    close_btn_.set_tooltip_text("关闭");
    close_btn_.set_valign(Gtk::Align::CENTER);
    close_btn_.signal_clicked().connect([this] { dismiss(); });
    header_bar_.append(close_btn_);
    dialog_frame_.append(header_bar_);
    dialog_frame_.append(header_sep_);
    content_stack_.set_hhomogeneous(false);
    content_stack_.set_vhomogeneous(false);
    content_stack_.set_transition_duration(180);
    content_stack_.add_css_class("canopy-modal-body");
    content_stack_.property_transition_running().signal_changed().connect(
        sigc::mem_fun(*this, &ModalDialogHost::remove_popped));
    body_.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    body_.set_propagate_natural_height(true);
    body_.set_child(content_stack_);
    dialog_frame_.append(body_);

    auto click = Gtk::GestureClick::create();
    click->set_button(1);
    click->set_propagation_phase(Gtk::PropagationPhase::BUBBLE);
    click->signal_pressed().connect(
        [this](int, double x, double y) { backdrop_press_outside_ = !point_in_dialog(x, y); });
    click->signal_released().connect([this](int, double x, double y) {
        if (std::exchange(backdrop_press_outside_, false) && open_ &&
            stack_pages_.back().options.close_on_backdrop_click && !point_in_dialog(x, y))
            dismiss();
    });
    scrim_layer_.add_controller(click);
}
ModalDialogHost::~ModalDialogHost() {
    stop_animation();
    prev_focus_destroy_.disconnect();
}
void ModalDialogHost::set_content(Gtk::Widget& content) {
    content_blur_.append(content);
}
void ModalDialogHost::attach_to_window(Gtk::Window& window) {
    window_ = &window;
    auto keys = Gtk::EventControllerKey::create();
    keys->set_name("modal-keys");
    keys->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    keys->signal_key_pressed().connect(sigc::mem_fun(*this, &ModalDialogHost::on_window_key_pressed), false);
    window.add_controller(keys);
}
bool ModalDialogHost::point_in_dialog(double x, double y) const {
    graphene_rect_t bounds;
    graphene_point_t point{float(x), float(y)};
    return gtk_widget_compute_bounds(GTK_WIDGET(dialog_frame_.gobj()), GTK_WIDGET(scrim_layer_.gobj()),
                                     &bounds) &&
           graphene_rect_contains_point(&bounds, &point);
}
void ModalDialogHost::capture_previous_focus() {
    prev_focus_ = window_ ? window_->get_focus() : nullptr;
    if (prev_focus_)
        prev_focus_destroy_ = prev_focus_->signal_destroy().connect([this] { prev_focus_ = nullptr; });
}
void ModalDialogHost::restore_previous_focus() {
    prev_focus_destroy_.disconnect();
    if (auto* focus = std::exchange(prev_focus_, nullptr); focus && focus->get_mapped())
        focus->grab_focus();
}
bool ModalDialogHost::on_window_key_pressed(guint key, guint, Gdk::ModifierType state) {
    if (!open_)
        return false;
    if (key == GDK_KEY_Escape) {
        const auto& opts = stack_pages_.back().options;
        if (depth() > 1 && opts.escape_pops_step)
            pop();
        else if (opts.close_on_escape)
            dismiss();
        return true;
    }
    if (key != GDK_KEY_Tab && key != GDK_KEY_ISO_Left_Tab)
        return false;
    bool reverse =
        key == GDK_KEY_ISO_Left_Tab || (state & Gdk::ModifierType::SHIFT_MASK) != Gdk::ModifierType{};
    auto dir = reverse ? Gtk::DirectionType::TAB_BACKWARD : Gtk::DirectionType::TAB_FORWARD;
    auto* focus = window_->get_focus();
    if (!focus || !focus->is_ancestor(dialog_frame_) || !dialog_frame_.child_focus(dir)) {
        window_->unset_focus();
        dialog_frame_.child_focus(dir);
    }
    return true;
}
void ModalDialogHost::focus_first_in_dialog() {
    auto focus = stack_pages_.back().options.on_focus_initial;
    if (focus)
        focus();
    auto* current = window_ ? window_->get_focus() : nullptr;
    auto* page = current_content();
    if (page && (!current || (current != page && !current->is_ancestor(*page))) &&
        !page->child_focus(Gtk::DirectionType::TAB_FORWARD))
        close_btn_.grab_focus();
}
bool ModalDialogHost::animations() {
    auto settings = get_settings();
    return settings && settings->property_gtk_enable_animations().get_value();
}
Gtk::Widget* ModalDialogHost::current_content() const noexcept {
    return stack_pages_.empty() ? nullptr : stack_pages_.back().widget;
}
void ModalDialogHost::sync_header_and_size() {
    const auto& opts = stack_pages_.back().options;
    title_label_.set_text(opts.title);
    subtitle_label_.set_text(opts.subtitle);
    subtitle_label_.set_visible(!opts.subtitle.empty());
    back_btn_.set_visible(depth() > 1);
    int width = get_width() > 48 ? std::min(opts.width, get_width() - 48) : opts.width;
    int height = get_height() > 64 ? std::min(opts.max_height, get_height() - 64) : opts.max_height;
    dialog_frame_.set_size_request(width, -1);
    body_.set_max_content_height(std::max(1, height - 80));
}
void ModalDialogHost::open(Gtk::Widget& page, ModalDialogOptions options) {
    dismiss_immediate();
    capture_previous_focus();
    content_blur_.set_can_target(false);
    content_blur_.set_can_focus(false);
    open_ = true;
    scrim_layer_.show();
    push(page, std::move(options));
    open_changed.emit(true);
    start_animation(true);
}
void ModalDialogHost::push(Gtk::Widget& page, ModalDialogOptions options) {
    if (!open_)
        return open(page, std::move(options));
    auto& entry =
        stack_pages_.emplace_back("page-" + std::to_string(next_page_seq_++), &page, std::move(options));
    content_stack_.add(page, entry.id);
    content_stack_.set_visible_child(entry.id, animations() ? Gtk::StackTransitionType::SLIDE_LEFT
                                                            : Gtk::StackTransitionType::NONE);
    sync_header_and_size();
    focus_first_in_dialog();
}
void ModalDialogHost::pop() {
    if (depth() <= 1)
        return dismiss();
    auto old = std::move(stack_pages_.back());
    stack_pages_.pop_back();
    content_stack_.set_visible_child(stack_pages_.back().id, animations()
                                                                 ? Gtk::StackTransitionType::SLIDE_RIGHT
                                                                 : Gtk::StackTransitionType::NONE);
    popped_.push_back(old.widget);
    remove_popped();
    sync_header_and_size();
    focus_first_in_dialog();
    if (old.options.on_closed)
        old.options.on_closed();
}
void ModalDialogHost::remove_popped() {
    if (!content_stack_.get_transition_running())
        for (auto* page : std::exchange(popped_, {}))
            content_stack_.remove(*page);
}
void ModalDialogHost::dismiss() {
    if (open_ && (!tick_id_ || anim_opening_))
        start_animation(false);
}
void ModalDialogHost::dismiss_immediate() {
    stop_animation();
    if (open_) {
        apply_progress(0);
        finish_close();
    }
}
void ModalDialogHost::finish_close() {
    open_ = false;
    backdrop_press_outside_ = false;
    scrim_layer_.hide();
    content_blur_.set_can_target(true);
    content_blur_.set_can_focus(true);
    auto pages = std::exchange(stack_pages_, {});
    clear_pages();
    open_changed.emit(false);
    restore_previous_focus();
    for (auto it = pages.rbegin(); it != pages.rend(); ++it)
        if (it->options.on_closed)
            it->options.on_closed();
}
void ModalDialogHost::clear_pages() {
    popped_.clear();
    while (auto* child = content_stack_.get_first_child())
        content_stack_.remove(*child);
}
void ModalDialogHost::apply_progress(double p) {
    progress_ = p;
    content_blur_.set_blur_radius(kTargetBlurRadius * p);
    scrim_layer_.set_opacity(p);
}
void ModalDialogHost::stop_animation() {
    if (tick_id_)
        remove_tick_callback(std::exchange(tick_id_, 0));
}
void ModalDialogHost::start_animation(bool opening) {
    stop_animation();
    if (!animations() || !get_mapped()) {
        apply_progress(opening ? 1 : 0);
        if (!opening)
            finish_close();
        return;
    }
    anim_opening_ = opening;
    anim_from_ = progress_;
    anim_start_us_ = get_frame_clock()->get_frame_time();
    apply_progress(progress_);
    tick_id_ = add_tick_callback([this](const Glib::RefPtr<Gdk::FrameClock>& clock) {
        auto ms = anim_opening_ ? kOpenDurationMs : kCloseDurationMs;
        double t = std::clamp((clock->get_frame_time() - anim_start_us_) / (ms * 1000.), 0., 1.);
        double eased = anim_opening_ ? 1. - std::pow(1. - t, 3) : t * t * t;
        apply_progress(std::lerp(anim_from_, anim_opening_ ? 1. : 0., eased));
        if (t < 1)
            return true;
        tick_id_ = 0;
        if (!anim_opening_)
            finish_close();
        return false;
    });
}
} // namespace canopy::ui
