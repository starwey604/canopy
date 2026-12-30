#pragma once
#include "check.h"
#include <gtkmm/button.h>
#include <gtkmm/label.h>
#include <gtkmm/window.h>
#include <gtk/gtk.h>
#include <filesystem>
#include <source_location>
#include <cstdlib>
#include <format>

namespace gtk_test {
template <class T, class Predicate> T* find(Gtk::Widget& root, const Predicate& predicate) {
    if (auto* w = dynamic_cast<T*>(&root); w && predicate(*w))
        return w;
    for (auto* w = root.get_first_child(); w; w = w->get_next_sibling())
        if (auto* match = find<T>(*w, predicate))
            return match;
    return nullptr;
}
template <class T> T& widget(Gtk::Widget& root, const char* name = nullptr) {
    auto* found = find<T>(root, [&](auto& w) { return !name || w.get_name() == name; });
    if (!found)
        throw std::runtime_error(std::string("Missing widget: ") + (name ? name : typeid(T).name()));
    return *found;
}
inline Gtk::Button& button(Gtk::Widget& root, const char* title) {
    auto* b = find<Gtk::Button>(root, [&](auto& w) { return w.get_label() == title; });
    if (!b)
        throw std::runtime_error(std::string("Missing button: ") + title);
    return *b;
}
inline bool contains(Gtk::Widget& root, const std::string& text) {
    return find<Gtk::Label>(root, [&](auto& w) {
        return w.get_mapped() && w.get_text().raw().find(text) != std::string::npos;
    });
}
inline void click(Gtk::Button& b) {
    if (!b.is_sensitive() || !b.get_mapped())
        throw std::runtime_error("Unavailable button: " + b.get_label().raw());
    g_signal_emit_by_name(b.gobj(), "clicked");
}
inline void click(Gtk::Widget& root, const char* name) {
    click(button(root, name));
}
// Click the button whose widget name is `name` (stable across copy changes).
inline void press(Gtk::Widget& root, const char* name) {
    click(widget<Gtk::Button>(root, name));
}
inline std::string label_text(Gtk::Widget& root, const char* name) {
    return widget<Gtk::Label>(root, name).get_text().raw();
}
// Point preferences at a fresh directory so tests never read or write the user's settings.
inline void isolate_settings() {
    auto dir = std::filesystem::current_path() / "canopy-test-settings" /
               std::format("{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(dir);
#ifdef _WIN32
    _putenv_s("CANOPY_CONFIG_DIR", dir.string().c_str());
#else
    setenv("CANOPY_CONFIG_DIR", dir.string().c_str(), 1);
#endif
}
inline void pump() {
    for (int n = 0; n < 25 && g_main_context_iteration(nullptr, false); ++n) {
    }
    std::this_thread::sleep_for(3ms);
}
template <class Predicate>
void wait(Predicate ready, std::source_location where = std::source_location::current()) {
    auto end = std::chrono::steady_clock::now() + 5s;
    while (!ready()) {
        if (std::chrono::steady_clock::now() > end)
            throw std::runtime_error(std::format("Timed out at {}:{}", where.file_name(), where.line()));
        pump();
    }
}
inline void settle(std::chrono::milliseconds duration = 100ms) {
    auto end = std::chrono::steady_clock::now() + duration;
    do
        pump();
    while (std::chrono::steady_clock::now() < end);
}
inline void right_click(Gtk::Widget& view, Gtk::Widget& child) {
    graphene_rect_t rect;
    CHECK(gtk_widget_compute_bounds(child.gobj(), view.gobj(), &rect));
    auto* list = gtk_widget_observe_controllers(view.gobj());
    bool sent = false;
    for (unsigned i = 0; i < g_list_model_get_n_items(list); ++i) {
        auto* c = g_list_model_get_item(list, i);
        if (GTK_IS_GESTURE_CLICK(c) && gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(c)) == 3) {
            g_signal_emit_by_name(c, "pressed", 1, rect.origin.x + rect.size.width / 2.,
                                  rect.origin.y + rect.size.height / 2.);
            sent = true;
        }
        g_object_unref(c);
    }
    g_object_unref(list);
    CHECK(sent);
}
inline void screenshot(Gtk::Window& window, const char* name) {
    auto* dir = std::getenv("CANOPY_TEST_SCREENSHOT_DIR");
    if (!dir || !*dir)
        return;
    std::filesystem::create_directories(dir);
    auto path = std::filesystem::path(dir) / name;
    settle(230ms);
    gtk_test_widget_wait_for_draw(GTK_WIDGET(window.gobj()));
    auto* w = GTK_WIDGET(window.gobj());
    auto* paintable = gtk_widget_paintable_new(w);
    GskRenderNode* node = nullptr;
    wait([&] {
        auto* snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), window.get_width(), window.get_height());
        node = gtk_snapshot_free_to_node(snapshot);
        return node != nullptr;
    });
    auto* renderer = gtk_native_get_renderer(gtk_widget_get_native(w));
    auto* texture = gsk_renderer_render_texture(renderer, node, nullptr);
    CHECK(texture && gdk_texture_get_width(texture) > 900 && gdk_texture_get_height(texture) > 500);
    CHECK(gdk_texture_save_to_png(texture, path.string().c_str()));
    g_object_unref(texture);
    gsk_render_node_unref(node);
    g_object_unref(paintable);
    CHECK(std::filesystem::file_size(path) > 1024);
}
} // namespace gtk_test
