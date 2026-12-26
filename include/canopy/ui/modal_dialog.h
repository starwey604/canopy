#pragma once
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/label.h>
#include <gtkmm/overlay.h>
#include <gtkmm/separator.h>
#include <gtkmm/stack.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/window.h>
#include <functional>
#include <string>
#include <vector>

namespace canopy::ui {

class BlurContainer final : public Gtk::Box {
  public:
    explicit BlurContainer(Gtk::Orientation orientation = Gtk::Orientation::VERTICAL, int spacing = 0);
    void set_blur_radius(double radius);
    double blur_radius() const noexcept { return radius_; }
    void set_blur_enabled(bool enabled);
    bool blur_enabled() const noexcept { return blur_enabled_; }

  protected:
    void snapshot_vfunc(const Glib::RefPtr<Gtk::Snapshot>& snapshot) override;

  private:
    double radius_{0.0};
    bool blur_enabled_{true};
};

struct ModalDialogOptions {
    std::string title;
    std::string subtitle;
    int width{640};      // Preferred dialog card width (clamped to host width - 48)
    int max_height{580}; // Preferred max height (clamped to host height - 48)
    bool close_on_backdrop_click{true};
    bool close_on_escape{true};
    bool escape_pops_step{true};       // When depth > 1, Esc pops back to Step 1 instead of dismissing all
    std::function<void()> on_closed{}; // Invoked once when modal finishes closing
    std::function<void()> on_focus_initial{}; // Invoked when this page becomes active
};

class ModalDialogHost final : public Gtk::Overlay {
  public:
    static constexpr double kTargetBlurRadius = 6.0;
    static constexpr double kOpenDurationMs = 160.0;
    static constexpr double kCloseDurationMs = 120.0;

    ModalDialogHost();
    ~ModalDialogHost() override;

    // Install main window body inside the blur container. Call once during MainWindow construction.
    void set_content(Gtk::Widget& content);

    // Attach window-level CAPTURE key controller for Esc & Tab focus trapping.
    void attach_to_window(Gtk::Window& window);

    // Replace any current stack and open a fresh modal dialog at depth 1.
    // `page` must be a Gtk::make_managed widget; ModalDialogHost parents and destroys it on pop/dismiss.
    void open(Gtk::Widget& page, ModalDialogOptions options);

    // Push a subsequent step (e.g. Step 1 catalog -> Step 2 brand form) with SLIDE_LEFT transition.
    void push(Gtk::Widget& page, ModalDialogOptions options);

    // Pop back to the previous step with SLIDE_RIGHT transition (if depth > 1), else dismiss().
    void pop();

    // Animate closed (or close synchronously if animations disabled).
    void dismiss();

    // Synchronous teardown for MainWindow::shutdown() — no animation, clears all pages immediately.
    void dismiss_immediate();

    bool is_open() const noexcept { return open_; }
    size_t depth() const noexcept { return stack_pages_.size(); }
    Gtk::Widget* current_content() const noexcept;
    BlurContainer& blur_container() noexcept { return content_blur_; }

    // Emitted whenever modal open state flips (used by MainWindow to isolate/dim HeaderBar controls).
    sigc::signal<void(bool)> open_changed;

  private:
    struct PageEntry {
        std::string id;
        Gtk::Widget* widget{};
        ModalDialogOptions options;
    };

    void sync_header_and_size();
    bool animations();
    void remove_popped();
    void start_animation(bool opening);
    void stop_animation();
    void apply_progress(double p);
    void finish_close();
    void clear_pages();
    void capture_previous_focus();
    void restore_previous_focus();
    bool on_window_key_pressed(guint keyval, guint keycode, Gdk::ModifierType state);
    bool point_in_dialog(double x, double y) const;
    void focus_first_in_dialog();

    BlurContainer content_blur_{Gtk::Orientation::VERTICAL, 0};

    // Overlay scrim & centered Shadcn dialog card
    Gtk::Box scrim_layer_{Gtk::Orientation::VERTICAL, 0};
    Gtk::Box dialog_frame_{Gtk::Orientation::VERTICAL, 0};
    Gtk::Box header_bar_{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Button back_btn_{"← 返回"};
    Gtk::Box title_box_{Gtk::Orientation::VERTICAL, 2};
    Gtk::Label title_label_;
    Gtk::Label subtitle_label_;
    Gtk::Button close_btn_{"×"};
    Gtk::Separator header_sep_{Gtk::Orientation::HORIZONTAL};
    Gtk::ScrolledWindow body_;
    Gtk::Stack content_stack_;
    std::vector<Gtk::Widget*> popped_; // Keep the outgoing page alive until the slide completes.

    Gtk::Window* window_{nullptr};
    Gtk::Widget* prev_focus_{nullptr};
    sigc::connection prev_focus_destroy_;

    std::vector<PageEntry> stack_pages_;
    uint64_t next_page_seq_{0};

    bool open_{false};
    bool backdrop_press_outside_{false};

    // Frame-clock animation state
    guint tick_id_{0};
    bool anim_opening_{false};
    gint64 anim_start_us_{0};
    double progress_{0.0};
    double anim_from_{0.0};
};

} // namespace canopy::ui
