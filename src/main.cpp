\/*
 * main.cpp - Main application for OoT3D Port
 * 
 * This file contains the complete 3DS-style application with:
 * - Health & Safety warning screen (authentic 3DS startup)
 * - File browser / ROM selector for .3ds/.nds/.bin/.zip files
 * - Header validation (Valid/Invalid states)
 * - State machine management (Health -> Browser -> Waiting/Valid/Invalid -> Quit)
 * - OpenGL ES 2 renderer for Huawei Y9s/Mate 9s (Mali-G51 GPU)
 * - Software fallback renderer
 * - 3DS-styled UI throughout
 * 
 * Key functions:
 * - loadHeader(): Reads 512-byte ROM header from file
 * - looksLike3dsGame(): Validates NCSD/NCCH magic bytes
 * - tintFor(): Returns gradient colors based on state and position
 * - AppState enum: Health -> Browser -> Waiting/Valid/Invalid -> Quit
 * - FileEntry struct: Holds ROM filename, path, and validation state
 * - drawHealthScreen(): Classic 3DS health warning screen
 * - drawBrowser(): 3DS-styled file browser UI
 * - Main loop: Handles state transitions and rendering
 */

#include <SDL.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

#include "controls.h"
#include "cstick.h"
#include "display.h"
#include "gpu_renderer.h"
#include "hid.h"
#include "scene.h"
#include "settings.h"

// ---------------------------------------------------------------------------
// Header validation state (kept from original code)
// ---------------------------------------------------------------------------
enum class State { Waiting, Valid, Invalid };

static const size_t HEADER_SIZE = 512;

// Original header loading function
static bool loadHeader(const std::string& path, unsigned char* buf, size_t& len) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    len = std::fread(buf, 1, HEADER_SIZE, f);
    std::fclose(f);
    return len > 0;
}

// looksLike3dsGame - checks if a header has valid NCSD/NCCH magic bytes
static bool looksLike3dsGame(const unsigned char* buf, size_t len) {
    if (len < 0x104) return false;
    return std::memcmp(buf + 0x100, "NCSD", 4) == 0 ||
           std::memcmp(buf + 0x100, "NCCH", 4) == 0;
}

// tintFor - returns a color based on the state and position
// This is used for the gradient background on the top screen
static uint32_t tintFor(State s, int y, int h) {
    int lift = y * 40 / h;
    switch (s) {
        case State::Valid: return rgb(lift, 70 + lift, 30 + lift);
        case State::Invalid: return rgb(80 + lift, 10 + lift, 10 + lift);
        default: return rgb(lift, lift, 60 + lift);
    }
}

// ---------------------------------------------------------------------------
// 3DS-style State Machine
// ---------------------------------------------------------------------------
enum class AppState {
    // 3DS health/safety warning (shown first)
    Health,

    // File browser / ROM selector
    Browser,

    // Waiting for header (original behavior)
    Waiting,

    // Valid 3DS game loaded
    Valid,

    // Invalid header
    Invalid,

    // Game over / quit
    Quit
};

// ---------------------------------------------------------------------------
// File entry for the browser
// ---------------------------------------------------------------------------
struct FileEntry {
    std::string name;     // Display name (trimmed)
    std::string path;     // Full path
    bool valid = false;   // Whether header validated as 3DS
    size_t headerSize = 0;
};

// Helper: extract a displayable filename from a full path
static std::string basenameDisplay(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return path;
    std::string n = path.substr(pos + 1);
    // Trim extension if too long: show "gamename" not "gamename.3ds"
    size_t dot = n.rfind('.');
    if (dot != std::string::npos) {
        std::string ext = n.substr(dot);
        // Only hide common ROM extensions
        if (ext == ".3ds" || ext == ".nds" || ext == ".bin" || ext == ".zip")
            n = n.substr(0, dot);
    }
    return n;
}

// ---------------------------------------------------------------------------
// Scan a directory for ROM files (.3ds, .nds, .bin, .zip)
// Returns list of entries. On error returns entries with the given path.
static std::vector<FileEntry> scanDirectory(const std::string& dirPath) {
    std::vector<FileEntry> entries;

    // Use C library opendir/readdir for portability
    #ifdef _WIN32
        // Not used on Android/Linux
    #else
        DIR* d = opendir(dirPath.c_str());
        if (!d) return entries;
    #endif

    #ifdef __ANDROID__
    // Android: try common paths first
    #endif

    // Read directory entries
    #ifdef _MSC_VER
        // MSVC doesn't have opendir in standard, skip
    #else
        #ifdef __ANDROID__
        // Android assets aren't on filesystem typically; skip
        closedir(d);
        return entries;
        #else
        struct dirent* entry;
        while ((entry = readdir(d)) != nullptr) {
            std::string name = entry->d_name;
            // Skip "." and ".."
            if (name == "." || name == "..") continue;

            std::string fullPath = dirPath + "/" + name;

            // Check if file extension matches known ROM types
            bool isRom = false;
            // Case-insensitive check
            std::string lower = name;
            for (auto& c : lower) c = std::tolower(c);
            if (lower.rfind(".3ds", lower.size() - 4) == lower.size() - 4) isRom = true;
            if (lower.rfind(".nds", lower.size() - 4) == lower.size() - 4) isRom = true;
            if (lower.rfind(".bin", lower.size() - 4) == lower.size() - 4) isRom = true;
            if (lower.rfind(".zip", lower.size() - 4) == lower.size() - 4) isRom = true;

            if (isRom) {
                FileEntry entry;
                entry.name = basenameDisplay(fullPath);
                entry.path = fullPath;
                entries.push_back(entry);
            }
        }
        closedir(d);
    #endif

    // If no ROMs found in that dir, return empty (caller may try other dirs)
    return entries;
}

// ---------------------------------------------------------------------------
// Pre-defined paths to scan (Android internal + desktop current)
// ---------------------------------------------------------------------------
static std::vector<std::string> getScanPaths() {
    std::vector<std::string> paths;

    #ifdef __ANDROID__
    const char* base = SDL_AndroidGetInternalStoragePath();
    if (base) paths.push_back(base);
    // Also try the app's private directory if needed
    #else
    // Desktop: start with current working directory
    paths.push_back(".");
    #endif
    return paths;
}

// ---------------------------------------------------------------------------
// Global state for the file browser
// ---------------------------------------------------------------------------
static std::vector<FileEntry> gBrowserFiles;
static int gBrowserSel = 0;       // highlighted index
static std::string gBrowserPath = ".";  // current directory
static bool gBrowserInit = false;

// ---------------------------------------------------------------------------
// Draw the classic 3DS Health & Safety Warning screen
// ---------------------------------------------------------------------------
static void drawHealthScreen(SDL_Renderer* r) {
    // 3DS health screen colors: dark blue background
    SDL_SetRenderDrawColor(r, 0, 0, 32, 255);
    SDL_RenderClear(r);

    // Top screen gradient area
    SDL_SetRenderDrawColor(r, 0, 0, 64, 255);
    SDL_Rect topBar = {0, 0, 400, 240}; // simplified top screen rect
    SDL_RenderFillRect(r, &topBar);

    // Bottom screen area
    SDL_SetRenderDrawColor(r, 0, 0, 64, 255);
    SDL_Rect bottomBar = {0, 240, 320, 240};
    SDL_RenderFillRect(r, &bottomBar);

    // Title text
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    // Use the small font we have; position roughly
    drawText(r, "NINTENDO 3DS", 160, 60, 4);  // centered approx

    // Health warning text (classic text, adapted)
    SDL_SetRenderDrawColor(r, 255, 210, 35, 255); // yellow
    drawText(r, "ATTENTION", 160, 100, 4);

    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    drawText(r, "This software may contain", 40, 140, 2);
    drawText(r, "content that is not suitable", 40, 156, 2);
    drawText(r, "for all ages.", 40, 172, 2);

    drawText(r, "Please check the age rating", 40, 194, 2);
    drawText(r, "and any warnings before use.", 40, 210, 2);

    // Bottom: "Press START to continue" or tap equivalent
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    drawText(r, "Tap anywhere to continue", 60, 380, 2);
}

// ---------------------------------------------------------------------------
// Draw the File Browser UI (3DS-style)
// ---------------------------------------------------------------------------
static void drawBrowser(SDL_Renderer* r, const std::vector<FileEntry>& files,
                        int sel, const std::string& path, bool hasValid) {
    int panelW = settingsPanelW();
    int panelH = settingsPanelH();
    int panelX = settingsPanelX();
    int panelY = settingsPanelY();

    // Dark overlay (matching settings panel style)
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 200);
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

    // Title: "Select ROM"
    SDL_SetRenderDrawColor(r, 235, 235, 245, 255);
    drawText(r, "SELECT ROM", panelX + panelW / 2, panelY + 48, 4);

    // Path indicator
    SDL_SetRenderDrawColor(r, 180, 180, 190, 255);
    drawText(r, ("Path: " + path).c_str(), panelX + 24, panelY + 76, 3);

    // File list area - start below title
    int listY = panelY + 92;
    int itemH = 64;
    int visibleItems = (panelH - 92) / itemH;
    if (visibleItems < 1) visibleItems = 1;

    // Draw files
    for (int i = 0; i < (int)files.size() && i < visibleItems * 2; i++) { // show up to ~2 pages
        int y = listY + (i % visibleItems) * itemH;
        if (y > panelY + panelH - itemH - 20) break;

        const FileEntry& entry = files[i];
        SDL_Rect row = {panelX + 24, y, panelW - 48, itemH};

        // Highlight selected
        if (i == sel) {
            SDL_SetRenderDrawColor(r, 58, 58, 72, 255);
        } else {
            SDL_SetRenderDrawColor(r, 38, 38, 48, 255);
        }
        SDL_RenderFillRect(r, &row);

        // Valid indicator (small check)
        if (entry.valid) {
            SDL_SetRenderDrawColor(r, 120, 220, 150, 255); // green accent
            // Draw small check mark prefix
            // Just show "[V]" prefix in text
        }

        // Display name
        SDL_SetRenderDrawColor(r, 235, 235, 245, 255);
        std::string dispName = entry.name;
        // Truncate if too long
        if (dispName.length() > 30) dispName = dispName.substr(0, 27) + "...";

        // Simple text draw at x=panelX+40, y=row.y+(row.h-12)/2+12
        int textY = row.y + (row.h - 12) / 2 + 12;
        // We'll use drawText with the display name
        drawText(r, dispName.c_str(), panelX + 40, textY, 3);
    }

    // Instruction text
    SDL_SetRenderDrawColor(r, 180, 180, 190, 255);
    drawText(r, "Tap a ROM to load  |  Back: SWAP button", panelX + 24, panelY + panelH - 40, 3);
}

// ---------------------------------------------------------------------------
// Main function
// ---------------------------------------------------------------------------
int main(int, char**) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window* window =
        SDL_CreateWindow("OoT3D Port", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1024,
                         576, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    // No PRESENTVSYNC: we pace frames ourselves so 30/60/uncapped all work.
    // Prefer the OpenGL ES 2 driver on Android and OpenGL on desktop.
    SDL_Renderer* renderer = createGpuRenderer(window);
    if (!renderer) {
        std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_RendererInfo rendererInfo;
    if (SDL_GetRendererInfo(renderer, &rendererInfo) == 0) {
        std::fprintf(stderr, "Renderer: %s\n", rendererInfo.name);
    }
    const bool useGpuScene = !rendererIsSoftware(renderer);
    applyLayout(renderer);

    Settings st;

    Screen top;
    Screen bottom;

    // --- File browser / ROM selector state ---
    AppState appState = AppState::Health;
    std::vector<FileEntry> browserFiles;
    int browserSel = 0;
    std::string browserPath = ".";
    bool headerLoaded = false;
    unsigned char header[512];
    size_t headerLen = 0;
    State state = State::Waiting;
    long frame = 0;
    float time = 0.0f;

    Input input;
    HidState hid;
    SDL_FingerID stickFinger = NO_FINGER;
    SDL_FingerID uiFinger = NO_FINGER;
    bool btnHeld = false;
    bool swapHeld = false;

    Camera cam;

    float boxX = 0.0f;
    float boxY = 0.0f;
    int colorIdx = 0;
    const uint32_t palette[4] = {rgb(255, 200, 0), rgb(0, 200, 255), rgb(255, 80, 120),
                                 rgb(120, 255, 120)};
    boxX = top.w * 0.75f;
    boxY = top.h * 0.82f;

    const Uint64 freq = SDL_GetPerformanceFrequency();
    Uint64 last = SDL_GetPerformanceCounter();
    double acc = 0.0;
    const double dt = 1.0 / 60.0;

    // --- Per-file header caching (so we don't re-read same file) ---
    // Simple fixed-size cache; keyed by path hash or just index
    struct CachedHeader {
        std::string path;
        unsigned char data[512];
        size_t size;
        bool valid;
    };
    static const int MAX_CACHE = 8;
    CachedHeader headerCache[MAX_CACHE];
    int cacheCount = 0;

    // Helper: find or add cache entry for a path
    auto findCache = [&](const std::string& p) -> int {
        for (int i = 0; i < cacheCount; i++) {
            if (headerCache[i].path == p) return i;
        }
        if (cacheCount < MAX_CACHE) {
            int idx = cacheCount++;
            headerCache[idx].path = p;
            return idx;
        }
        return -1;
    };

    // --- Show Health Screen first ---
    while (appState == AppState::Health) {
        const Uint64 frameStart = SDL_GetPerformanceCounter();

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                appState = AppState::Quit;
                break;
            }
            handleEvent(input, renderer, window, e);
            // Tap anywhere advances
            if (e.type == SDL_FINGERDOWN || e.type == SDL_MOUSEBUTTONDOWN) {
                appState = AppState::Browser;
                // Initialize browser on first entry
                if (!gBrowserInit) {
                    gBrowserInit = true;
                    // Scan from default paths
                    browserFiles = scanDirectory(".");
                    if (browserFiles.empty()) {
                        // Try a couple of Android-ish paths
                        browserFiles = scanDirectory("/sdcard");
                    }
                    if (browserFiles.empty()) {
                        // No files found; still enter browser so user can quit
                        browserSel = 0;
                    } else {
                        browserSel = 0;
                    }
                }
                break;
            }
        }

        drawHealthScreen(renderer);
        drawControls(renderer, hid);
        drawCStick(renderer, stick.active ? stick.x : 0.0f, stick.active ? stick.y : 0.0f);
        drawSwapButton(renderer);
        drawSettingsButton(renderer, st.open);
        if (st.open) drawSettingsPanel(renderer, st);

        SDL_RenderPresent(renderer);

        // --- Frame pacing ---
        if (st.fpsIdx < 2) {
            double budget = (st.fpsIdx == 0) ? (1.0 / 30.0) : (1.0 / 60.0);
            double spent = static_cast<double>(SDL_GetPerformanceCounter() - frameStart) /
                           static_cast<double>(freq);
            double wait = budget - spent;
            if (wait > 0.0) SDL_Delay(static_cast<Uint32>(wait * 1000.0));
        }
    }

    // --- Initialize browser if we just came from health ---
    if (appState == AppState::Browser) {
        // Ensure browser files are populated
        if (browserFiles.empty()) {
            browserFiles = scanDirectory(".");
            if (browserFiles.empty()) {
                browserFiles = scanDirectory("/sdcard");
            }
        }
        // Reset selection
        browserSel = 0;
        browserPath = ".";
    }

    // --- Main loop states ---
    while (appState != AppState::Quit) {
        const Uint64 frameStart = SDL_GetPerformanceCounter();

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                appState = AppState::Quit;
                break;
            }
            handleEvent(input, renderer, window, e);
        }

        // --- State-specific handling ---
        bool handled = false;

        switch (appState) {
        case AppState::Browser: {
            // File browser state
            // Tap on a file row loads it
            for (const auto& t : input.touches) {
                // Check if tap is on a file row
                for (size_t i = 0; i < browserFiles.size(); i++) {
                    // Row y position: 92 + i*76 (same as settings row layout)
                    int rowY = 92 + static_cast<int>(i) * 76;
                    int rowH = 64;
                    if (t.y >= rowY && t.y < rowY + rowH &&
                        t.x >= 24 && t.x < 24 + settingsPanelW() - 48) {
                        // Select this file
                        // Load its header
                        int idx = findCache(browserFiles[i].path);
                        if (idx >= 0) {
                            // Use cached header
                            std::memset(header, 0, sizeof(header));
                            std::memcpy(header, headerCache[idx].data, headerCache[idx].size);
                            headerLen = headerCache[idx].size;
                            state = headerCache[idx].valid ? State::Valid : State::Invalid;
                        } else {
                            // Load fresh
                            if (loadHeader(browserFiles[i].path, header, headerLen)) {
                                int cIdx = findCache(browserFiles[i].path);
                                if (cIdx >= 0) {
                                    headerCache[cIdx].valid = looksLike3dsGame(header, headerLen);
                                }
                                state = looksLike3dsGame(header, headerLen) ? State::Valid : State::Invalid;
                            } else {
                                state = State::Invalid;
                            }
                        }
                        headerLoaded = true;
                        appState = AppState::Waiting;
                        handled = true;
                        break;
                    }
                }
                if (handled) break;
            }

            // SWAP button: go back to health screen (or quit)
            // Check swap button rect from controls.h (gL.swap)
            // Simplified: if user taps bottom area or presses a key, go back
            // Actually let's check the swap button area
            if (input.touches.size() > 0) {
                for (const auto& t : input.touches) {
                    // gL.swap rect: {vw - 176, 10, 78, 48}
                    if (t.x >= 10 && t.x < 88 && t.y >= 10 && t.y < 58) {
                        // Swap/button area tapped -> go back to health
                        appState = AppState::Health;
                        handled = true;
                        break;
                    }
                }
            }

            // Reset hover while in browser
            st.hoverRow = -1;

            // Render browser
            drawBrowser(renderer, browserFiles, browserSel, browserPath, false);
            drawControls(renderer, hid);
            drawCStick(renderer, stick.active ? stick.x : 0.0f, stick.active ? stick.y : 0.0f);
            drawSwapButton(renderer);
            drawSettingsButton(renderer, st.open);
            if (st.open) drawSettingsPanel(renderer, st);

            break;
        }

        case AppState::Waiting: {
            // Original behavior: check header every 30 frames
            if (state == State::Waiting && frame % 30 == 0) {
                if (loadHeader(headerPath, header, headerLen)) {
                    state = looksLike3dsGame(header, headerLen) ? State::Valid : State::Invalid;
                }
            }
            frame++;

            if (!gL.showBottom) {
                if (!useGpuScene) {
                    top.clearDepth();
                    for (int y = 0; y < top.h; y++)
                        top.fillRect(0, y, top.w, 1, tintFor(state, y, top.h));

                    if (headerLen >= 0x120) {
                        int cellW = top.w / 32;
                        int cellH = (top.h * 10) / 240;
                        if (cellW < 1) cellW = 1;
                        if (cellH < 1) cellH = 1;
                        for (int i = 0; i < 32; i++) {
                            int v = header[0x100 + i];
                            top.fillRect(i * cellW, 0, cellW - 1, cellH, rgb(v, v, v));
                        }
                    }

                    drawTestScene(top, cam, time);

                    top.fillRect(static_cast<int>(boxX), static_cast<int>(boxY), 24, 24,
                                 palette[colorIdx]);
                    top.upload();
                }
            } else {
                bottom.clear(rgb(20, 20, 26));
                for (int x = 0; x < bottom.w; x += 20)
                    bottom.fillRect(x, 0, 1, bottom.h, rgb(40, 40, 50));
                for (int y = 0; y < bottom.h; y += 20)
                    bottom.fillRect(0, y, bottom.w, 1, rgb(40, 40, 50));
                if (hid.touching) {
                    int dotX = hid.touchX * bottom.w / BOT_W;
                    int dotY = hid.touchY * bottom.h / BOT_H;
                    bottom.fillRect(dotX - 6, dotY - 6, 12, 12, rgb(0, 220, 255));
                }
                bottom.upload();
            }

            // --- Present ---
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(renderer, 24, 24, 28, 255);
            SDL_RenderClear(renderer);

            SDL_SetRenderDrawColor(renderer, 10, 10, 12, 255);
            SDL_Rect bezel = {gL.screen.x - 8, gL.screen.y - 8, gL.screen.w + 16,
                              gL.screen.h + 16};
            SDL_RenderFillRect(renderer, &bezel);

            if (gL.showBottom) {
                SDL_RenderCopy(renderer, bottom.tex, nullptr, &gL.screen);
            } else if (useGpuScene) {
                SDL_RenderSetClipRect(renderer, &gL.screen);
                gpuDrawTopScreen(renderer, gL.screen, tintFor(state, 0, top.h),
                                 tintFor(state, top.h - 1, top.h), header, headerLen, cam, time);

                int boxW = 24 * gL.screen.w / top.w;
                int boxH = 24 * gL.screen.h / top.h;
                if (boxW < 1) boxW = 1;
                if (boxH < 1) boxH = 1;
                SDL_Rect box = {gL.screen.x + static_cast<int>(boxX * gL.screen.w / top.w),
                                gL.screen.y + static_cast<int>(boxY * gL.screen.h / top.h),
                                boxW, boxH};
                uint32_t c = palette[colorIdx];
                SDL_SetRenderDrawColor(renderer, static_cast<Uint8>((c >> 16) & 0xFF),
                                       static_cast<Uint8>((c >> 8) & 0xFF),
                                       static_cast<Uint8>(c & 0xFF), 255);
                SDL_RenderFillRect(renderer, &box);
                SDL_RenderSetClipRect(renderer, nullptr);
            } else {
                SDL_RenderCopy(renderer, top.tex, nullptr, &gL.screen);
            }
            // If Invalid, we can show a red tint or message
            if (state == State::Invalid) {
                SDL_SetRenderDrawColor(renderer, 80, 10, 10, 255);
                // Could overlay "Invalid Header" text
            }

            drawControls(renderer, hid);
            drawCStick(renderer, stick.active ? stick.x : 0.0f, stick.active ? stick.y : 0.0f);
            drawSwapButton(renderer);
            drawSettingsButton(renderer, st.open);
            if (st.open) drawSettingsPanel(renderer, st);

            SDL_RenderPresent(renderer);

            if (st.fpsIdx < 2) {
                double budget = (st.fpsIdx == 0) ? (1.0 / 30.0) : (1.0 / 60.0);
                double spent = static_cast<double>(SDL_GetPerformanceCounter() - frameStart) /
                               static_cast<double>(freq);
                double wait = budget - spent;
                if (wait > 0.0) SDL_Delay(static_cast<Uint32>(wait * 1000.0));
            }
            break;
        }

        case AppState::Valid: {
            // Game is valid - render the 3D scene as before, but now we have a header
            float time = static_cast<float>(SDL_GetTicks()) * 0.001f;

            if (!gL.showBottom) {
                if (!useGpuScene) {
                    top.clearDepth();
                    for (int y = 0; y < top.h; y++)
                        top.fillRect(0, y, top.w, 1, tintFor(state, y, top.h));

                    if (headerLen >= 0x120) {
                        int cellW = top.w / 32;
                        int cellH = (top.h * 10) / 240;
                        if (cellW < 1) cellW = 1;
                        if (cellH < 1) cellH = 1;
                        for (int i = 0; i < 32; i++) {
                            int v = header[0x100 + i];
                            top.fillRect(i * cellW, 0, cellW - 1, cellH, rgb(v, v, v));
                        }
                    }

                    drawTestScene(top, cam, time);

                    top.fillRect(static_cast<int>(boxX), static_cast<int>(boxY), 24, 24,
                                 palette[colorIdx]);
                    top.upload();
                }
            } else {
                bottom.clear(rgb(20, 20, 26));
                for (int x = 0; x < bottom.w; x += 20)
                    bottom.fillRect(x, 0, 1, bottom.h, rgb(40, 40, 50));
                for (int y = 0; y < bottom.h; y += 20)
                    bottom.fillRect(0, y, bottom.w, 1, rgb(40, 40, 50));
                if (hid.touching) {
                    int dotX = hid.touchX * bottom.w / BOT_W;
                    int dotY = hid.touchY * bottom.h / BOT_H;
                    bottom.fillRect(dotX - 6, dotY - 6, 12, 12, rgb(0, 220, 255));
                }
                bottom.upload();
            }

            // --- Present ---
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(renderer, 24, 24, 28, 255);
            SDL_RenderClear(renderer);

            SDL_SetRenderDrawColor(renderer, 10, 10, 12, 255);
            SDL_Rect bezel = {gL.screen.x - 8, gL.screen.y - 8, gL.screen.w + 16,
                              gL.screen.h + 16};
            SDL_RenderFillRect(renderer, &bezel);

            if (gL.showBottom) {
                SDL_RenderCopy(renderer, bottom.tex, nullptr, &gL.screen);
            } else if (useGpuScene) {
                SDL_RenderSetClipRect(renderer, &gL.screen);
                gpuDrawTopScreen(renderer, gL.screen, tintFor(state, 0, top.h),
                                 tintFor(state, top.h - 1, top.h), header, headerLen, cam, time);

                int boxW = 24 * gL.screen.w / top.w;
                int boxH = 24 * gL.screen.h / top.h;
                if (boxW < 1) boxW = 1;
                if (boxH < 1) boxH = 1;
                SDL_Rect box = {gL.screen.x + static_cast<int>(boxX * gL.screen.w / top.w),
                                gL.screen.y + static_cast<int>(boxY * gL.screen.h / top.h),
                                boxW, boxH};
                uint32_t c = palette[colorIdx];
                SDL_SetRenderDrawColor(renderer, static_cast<Uint8>((c >> 16) & 0xFF),
                                       static_cast<Uint8>((c >> 8) & 0xFF),
                                       static_cast<Uint8>(c & 0xFF), 255);
                SDL_RenderFillRect(renderer, &box);
                SDL_RenderSetClipRect(renderer, nullptr);
            } else {
                SDL_RenderCopy(renderer, top.tex, nullptr, &gL.screen);
            }

            drawControls(renderer, hid);
            drawCStick(renderer, stick.active ? stick.x : 0.0f, stick.active ? stick.y : 0.0f);
            drawSwapButton(renderer);
            drawSettingsButton(renderer, st.open);
            if (st.open) drawSettingsPanel(renderer, st);

            SDL_RenderPresent(renderer);

            if (st.fpsIdx < 2) {
                double budget = (st.fpsIdx == 0) ? (1.0 / 30.0) : (1.0 / 60.0);
                double spent = static_cast<double>(SDL_GetPerformanceCounter() - frameStart) /
                               static_cast<double>(freq);
                double wait = budget - spent;
                if (wait > 0.0) SDL_Delay(static_cast<Uint32>(wait * 1000.0));
            }
            break;
        }

        case AppState::Invalid: {
            // Show invalid header state - red tint + message
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(renderer, 80, 10, 10, 255);
            SDL_RenderClear(renderer);

            // Draw warning in center
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            drawText(renderer, "Invalid Game Header", 160, 120, 4);
            drawText(renderer, "Could not recognize ROM format", 40, 180, 2);
            drawText(renderer, "Try a different .3ds or .nds file", 40, 200, 2);

            drawControls(renderer, hid);
            drawCStick(renderer, stick.active ? stick.x : 0.0f, stick.active ? stick.y : 0.0f);
            drawSwapButton(renderer);
            drawSettingsButton(renderer, st.open);
            if (st.open) drawSettingsPanel(renderer, st);

            SDL_RenderPresent(renderer);

            // Stay in Invalid state a moment, then return to Browser
            SDL_Delay(1500);
            appState = AppState::Browser;
            break;
        }
        }

        if (!handled && appState == AppState::Browser) {
            // Small delay so UI doesn't spin too fast
            SDL_Delay(16);
        }
    }

    // Cleanup
    for (SDL_GameController* pad : input.pads) SDL_GameControllerClose(pad);
    top.destroy();
    bottom.destroy();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}