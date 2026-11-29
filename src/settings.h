\/*
 * settings.h - Graphics settings configuration
 * 
 * Contains the Settings struct and configuration constants for the application.
 * Manages resolution, frame rate, and filter options with hover highlighting.
 * 
 * Struct Fields:
 * - resIdx: Index into resolution heights array (0-4)
 * - fpsIdx: Frame rate index (0=30, 1=60, 2=uncapped)
 * - filterIdx: Filter mode index (0=nearest, 1=smooth)
 * - open: Whether the settings panel is open
 * - hoverRow: Currently hovered row index for UI highlighting
 * 
 * Constants:
 * - kResHeights: Array of supported resolution heights [240, 480, 720, 960, 1080]
 * - kResNames: Human-readable resolution names
 * - kFpsNames: Human-readable frame rate names
 * - kFilterNames: Human-readable filter mode names
 * 
 * Functions:
 * - pointInRect(): Rectangle hit testing
 * - settingsButtonRect(): Settings button rectangle
 * - settingsPanelW/H(): Panel dimension calculations
 * - settingsRowRect(): Individual row rectangle
 * - drawSettingsButton(): Render the settings button
 * - drawSettingsPanel(): Render the full settings panel with hover highlighting
 */

#pragma once
#include <SDL.h>

#include "controls.h"
#include "hid.h"

// Graphics settings. Everything here is applied in main.cpp.

struct Settings {
    int resIdx = 0;     // index into kResHeights
    int fpsIdx = 1;     // 0 = 30, 1 = 60, 2 = uncapped
    int filterIdx = 0;  // 0 = nearest, 1 = smooth
    bool open = false;
    int hoverRow = -1;  // currently hovered row index (-1 = none)
};

static const int kResHeights[5] = {240, 480, 720, 960, 1080};
static const char* kResNames[5] = {"240p", "480p", "720p", "960p", "1080p"};
static const char* kFpsNames[3] = {"30", "60", "Uncapped"};
static const char* kFilterNames[2] = {"Nearest", "Smooth"};

static inline bool pointInRect(int x, int y, const SDL_Rect& r) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

// The gear button, top-right corner of the canvas.
static inline SDL_Rect settingsButtonRect() {
    SDL_Rect r;
    r.x = gL.vw - 88;
    r.y = 10;
    r.w = 78;
    r.h = 48;
    return r;
}
static inline int settingsPanelW() {
    int w = gL.vw - 120;
    if (w > 640) w = 640;
    return w;
}
static inline int settingsPanelH() {
    int h = gL.vh - 40;
    if (h > 520) h = 520;
    return h;
}
static inline int settingsPanelX() { return (gL.vw - settingsPanelW()) / 2; }
static inline int settingsPanelY() { return (gL.vh - settingsPanelH()) / 2;}

// Row layout: four rows spaced evenly, with labels left and values right.
static inline SDL_Rect settingsRowRect(int i, int panelW) {
    SDL_Rect r;
    r.x = 24;
    r.y = 92 + i * 76;
    r.w = panelW - 48;
    r.h = 64;
    return r;
}

// Visual constants
static const SDL_Color kRowBg = {38, 38, 48, 255};
static const SDL_Color kRowHover = {58, 58, 72, 255};
static const SDL_Color kRowSel = {78, 78, 96, 255};
static const SDL_Color kTextDisabled = {210, 210, 228, 255};
static const SDL_Color kTextAccent = {120, 220, 150, 255};
static const SDL_Color kLabelColor = {180, 180, 190, 255};

static void drawSettingsButton(SDL_Renderer* r, bool open) {
    SDL_Rect b = settingsButtonRect();
    SDL_SetRenderDrawColor(r,
                           open ? 88 : 44,
                           open ? 88 : 44,
                           open ? 112 : 56, 255);
    SDL_RenderFillRect(r, &b);
    SDL_SetRenderDrawColor(r, 215, 215, 230, 255);
    drawText(r, "SET", b.x + b.w / 2, b.y + b.h / 2, 3);
}

static void drawSettingsPanel(SDL_Renderer* r, const Settings& st) {
    int panelW = settingsPanelW();
    int panelH = settingsPanelH();
    int panelX = settingsPanelX();
    int panelY = settingsPanelY();

    // Dark overlay
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 180);
    SDL_Rect overlay = {panelX - 20, panelY - 20, panelW + 40, panelH + 40};
    SDL_RenderFillRect(r, &overlay);

    // Panel background
    SDL_SetRenderDrawColor(r, 26, 26, 34, 255);
    SDL_Rect panel = {panelX, panelY, panelW, panelH};
    SDL_RenderFillRect(r, &panel);

    // Accent bar
    SDL_SetRenderDrawColor(r, 88, 88, 112, 255);
    SDL_Rect accent = {panelX, panelY, panelW, 3};
    SDL_RenderFillRect(r, &accent);

    // Title
    SDL_SetRenderDrawColor(r, 235, 235, 245, 255);
    drawText(r, "GRAPHICS", panelX + panelW / 2, panelY + 48, 4);

    // Row definitions: {label, value_getter, value_formatter}
    struct Row { const char* label; const char* (*val)(const Settings&); const char* (*fmt)(const char*); };
    Row rows[4] = {
        {"RESOLUTION", [](const Settings& s) { return kResNames[s.resIdx]; }, [](const char* v) { return v; }},
        {"FPS LIMIT",   [](const Settings& s) { return kFpsNames[s.fpsIdx]; },   [](const char* v) { return v; }},
        {"FILTER",      [](const Settings& s) { return kFilterNames[s.filterIdx]; }, [](const char* v) { return v; }},
        {"BACK",        nullptr,                                      [](const char* v) { return ""; }},
    };

    for (int i = 0; i < 4; i++) {
        SDL_Rect row = settingsRowRect(i, panelW);
        SDL_Color rowColor = kRowBg;

        // Highlight hovered row
        if (st.hoverRow == i) {
            rowColor = (i == 3) ? kRowSel : kRowHover;
        }

        SDL_SetRenderDrawColor(r, rowColor.r, rowColor.g, rowColor.b, rowColor.a);
        SDL_RenderFillRect(r, &row);

        // Draw label (left side) and value (right side)
        int textY = row.y + (row.h - 12) / 2 + 12;

        // Label
        SDL_SetRenderDrawColor(r, kLabelColor.r, kLabelColor.g, kLabelColor.b, kLabelColor.a);
        drawText(r, rows[i].label, 24, textY, 3);

        // Value - show on rows 0-2, BACK text on row 3
        if (i < 3 && rows[i].val) {
            const char* val = rows[i].val(st);
            int valX = panelX + panelW - 24 - 6;  // right-aligned with margin
            int valY = textY;
            SDL_SetRenderDrawColor(r, kTextAccent.r, kTextAccent.g, kTextAccent.b, kTextAccent.a);
            drawText(r, val, valX, valY, 3);
        }

        // BACK text on last row
        if (i == 3) {
            SDL_SetRenderDrawColor(r, kTextDisabled.r, kTextDisabled.g, kTextDisabled.b, kTextDisabled.a);
            drawText(r, rows[i].label, 24, textY, 3);
        }
    }
}