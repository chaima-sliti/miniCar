/**
 * Screen.h
 * Abstract base class for every UI screen (Dashboard, Tasks, Calendar, ...).
 * Each concrete screen builds its own LVGL widget tree in create() and
 * tears it down in destroy(). ScreenManager owns the lifecycle.
 */
#pragma once

#include <lvgl.h>

class Screen {
public:
    virtual ~Screen() {}

    /**
     * @brief Build the widget tree for this screen.
     * @param parent The container to attach widgets to. This is
     * ScreenManager's content container, NOT the whole physical screen —
     * the top bar / bottom nav live outside it, owned by AppShell.
     */
    virtual void create(lv_obj_t *parent) = 0;

    /**
     * @brief Destroy the widget tree. Default implementation deletes root
     * if the subclass stored it there; override if you need extra cleanup.
     */
    virtual void destroy()
    {
        if (root != nullptr) {
            lv_obj_del(root);
            root = nullptr;
        }
    }

    /**
     * @brief Called when underlying data changed (e.g. TaskRepository
     * synced new data from the server) and this screen should reflect
     * it, without a full navigation switch.
     *
     * Default: brute-force full rebuild (destroy + recreate against the
     * same parent). Correct for any screen, but can cause a visible
     * flash or lose in-progress UI state (like keyboard focus).
     * Override for a cheaper, more targeted refresh — see
     * TasksScreen::refresh() for an example.
     */
    virtual void refresh()
    {
        if (root != nullptr) {
            lv_obj_t *parent = lv_obj_get_parent(root);
            destroy();
            create(parent);
        }
    }

    /**
     * @brief Human-readable name, useful for logging/debugging navigation.
     */
    virtual const char *getName() { return "Screen"; }

protected:
    lv_obj_t *root = nullptr;  // Top-level container for this screen's widgets
};
