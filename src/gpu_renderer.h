\/*
 * gpu_renderer.h - OpenGL renderer optimized for Huawei Y9s/Mate 9s
 * 
 * Contains the renderer selection and 3D rendering pipeline for the application.
 * Features a 3-stage fallback chain for maximum compatibility:
 * 1. OpenGL ES 2 on Android (Mali-G51 GPU in Huawei Y9s/Mate 9s, Kirin 710)
 * 2. OpenGL on desktop
 * 3. Software renderer (always available as last resort)
 * 
 * Structs and Functions:
 * - CpuTri: Triangle structure for CPU rendering
 * - gpuColor(): Color shading function
 * - gpuProject(): Perspective projection from view space to screen pixels
 * - gpuAddCube(): Generate cube triangles with shading
 * - gpuDrawGrid(): Draw grid lines on the screen
 * - gpuDrawTestScene(): Render the test scene (ground grid + cubes)
 * - gpuDrawTopScreen(): Draw the complete top screen including gradient, header, and 3D scene
 * - rendererIsSoftware(): Check if the current renderer is software
 * - createGpuRenderer(): Create renderer with fallback chain
 * - rendererIsSoftware(): Detect software renderer
 */

#pragma once
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "display.h"
#include "scene.h"

// ---------------------------------------------------------------------------
// Renderer selection
//
// Android: ask SDL for the OpenGL ES 2 driver. That is the path that runs on
// the Mali-G51 GPU in a Huawei Y9s (Kirin 710). Desktop: ask for OpenGL.
// If the requested driver cannot start, fall back to SDL's default accelerated
// renderer and finally to software, so the app always has a way to run.
// ---------------------------------------------------------------------------
static SDL_Renderer* createGpuRenderer(SDL_Window* window) {
    // Force the desired render driver hint before creating the renderer.
    // Android targets OpenGL ES 2 (compatible with Mali-G51 in Huawei devices).
    // Desktop targets classic OpenGL.
#ifdef __ANDROID__
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
#else
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl");
#endif

    // Attempt creation with the requested driver + accelerated flag.
    SDL_Renderer* r = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (!r) {
        // Preferred driver failed; reset hint and try default accelerated path.
        SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
        r = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    }
    // Last-resort: software renderer (always available).
    if (!r) {
        r = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    }
    return r;
}

/** Return true if *r* is an SDL software renderer. */
static bool rendererIsSoftware(SDL_Renderer* r) {
    SDL_RendererInfo info{};
    if (!r || SDL_GetRendererInfo(r, &info) != 0) return false;
    return (info.flags & SDL_RENDERER_SOFTWARE) != 0;
}

// ---------------------------------------------------------------------------
// GPU test scene
//
// The CPU path in scene.h rasterizes triangles into a Screen buffer. This path
// projects the same geometry and sends triangles to the renderer, which uses
// the OpenGL/GLES backend on Android. There is no depth buffer here, so the
// cube triangles are sorted back-to-front before they are submitted.
// ---------------------------------------------------------------------------
struct GpuTri {
    SDL_Vertex v[3];
    float z;
};

static inline SDL_Color gpuColor(uint32_t color, float shade = 1.0f) {
    SDL_Color out;
    int r = static_cast<int>(((color >> 16) & 0xFF) * shade);
    int g = static_cast<int>(((color >> 8) & 0xFF) * shade);
    int b = static_cast<int>((color & 0xFF) * shade);
    out.r = static_cast<Uint8>(r > 255 ? 255 : r);
    out.g = static_cast<Uint8>(g > 255 ? 255 : g);
    out.b = static_cast<Uint8>(b > 255 ? 255 : b);
    out.a = 255;
    return out;
}

// View-space point -> pixels inside the destination rect.
static inline void gpuProject(Vec3 p, float focal, const SDL_Rect& dst,
                              float& sx, float& sy, float& z) {
    z = p.z;
    if (z < 0.1f) z = 0.1f;
    float f = focal * static_cast<float>(dst.h) * 0.5f;
    sx = static_cast<float>(dst.x) + static_cast<float>(dst.w) * 0.5f + p.x * f / z;
    sy = static_cast<float>(dst.y) + static_cast<float>(dst.h) * 0.5f - p.y * f / z;
}

static void gpuAddCube(std::vector<GpuTri>& out, const SDL_Rect& dst, const Camera& cam,
                       Vec3 center, float scale, float objYaw, float objPitch,
                       uint32_t baseColor) {
    Vec3 v[8];
    float sx[8], sy[8], sz[8];

    float ocy = std::cos(objYaw), osy = std::sin(objYaw);
    float ocp = std::cos(objPitch), osp = std::sin(objPitch);

    for (int i = 0; i < 8; i++) {
        Vec3 p = kCubeVerts[i];
        p.x *= scale;
        p.y *= scale;
        p.z *= scale;

        Vec3 a = v3(p.x * ocy + p.z * osy, p.y, -p.x * osy + p.z * ocy);
        Vec3 b = v3(a.x, a.y * ocp - a.z * osp, a.y * osp + a.z * ocp);
        b.x += center.x;
        b.y += center.y;
        b.z += center.z;

        v[i] = viewV(b, cam);
        gpuProject(v[i], cam.focal, dst, sx[i], sy[i], sz[i]);
    }

    for (int t = 0; t < 12; t++) {
        int i0 = kCubeTris[t][0], i1 = kCubeTris[t][1], i2 = kCubeTris[t][2];

        Vec3 n = normalizeV(crossV(subV(v[i1], v[i0]), subV(v[i2], v[i0])));
        float lit = dotV(n, kLight);
        if (lit < 0.0f) lit = 0.0f;
        float shade = 0.18f + 0.82f * lit;
        SDL_Color c = gpuColor(baseColor, shade);

        GpuTri tri;
        tri.v[0].position = {sx[i0], sy[i0]};
        tri.v[1].position = {sx[i1], sy[i1]};
        tri.v[2].position = {sx[i2], sy[i2]};
        tri.v[0].color = c;
        tri.v[1].color = c;
        tri.v[2].color = c;
        tri.v[0].tex_coord = {0.0f, 0.0f};
        tri.v[1].tex_coord = {0.0f, 0.0f};
        tri.v[2].tex_coord = {0.0f, 0.0f};
        tri.z = (sz[i0] + sz[i1] + sz[i2]) / 3.0f;
        out.push_back(tri);
    }
}

static void gpuDrawGrid(SDL_Renderer* r, const SDL_Rect& dst, const Camera& cam, float y) {
    const int N = 5;

    for (int i = -N; i <= N; i++) {
        uint32_t col = (i == 0) ? rgb(70, 110, 70) : rgb(40, 62, 40);
        SDL_SetRenderDrawColor(r, static_cast<Uint8>((col >> 16) & 0xFF),
                               static_cast<Uint8>((col >> 8) & 0xFF),
                               static_cast<Uint8>(col & 0xFF), 255);

        float x0, y0, z0, x1, y1, z1;

        Vec3 a = viewV(v3(-N, y, static_cast<float>(i)), cam);
        Vec3 b = viewV(v3(N, y, static_cast<float>(i)), cam);
        gpuProject(a, cam.focal, dst, x0, y0, z0);
        gpuProject(b, cam.focal, dst, x1, y1, z1);
        SDL_RenderDrawLine(r, static_cast<int>(x0), static_cast<int>(y0),
                           static_cast<int>(x1), static_cast<int>(y1));

        Vec3 c = viewV(v3(static_cast<float>(i), y, -N), cam);
        Vec3 d = viewV(v3(static_cast<float>(i), y, N), cam);
        gpuProject(c, cam.focal, dst, x0, y0, z0);
        gpuProject(d, cam.focal, dst, x1, y1, z1);
        SDL_RenderDrawLine(r, static_cast<int>(x0), static_cast<int>(y0),
                           static_cast<int>(x1), static_cast<int>(y1));
    }
}

static void gpuDrawTestScene(SDL_Renderer* r, const SDL_Rect& dst, const Camera& cam,
                             float time) {
    // The grid is the ground, so it is always behind the cubes.
    gpuDrawGrid(r, dst, cam, -1.25f);

    std::vector<GpuTri> tris;
    tris.reserve(24);

    gpuAddCube(tris, dst, cam, v3(0.0f, 0.0f, 0.0f), 0.9f, time * 0.7f, time * 0.35f,
               rgb(90, 220, 130));

    float orb = time * 0.9f;
    gpuAddCube(tris, dst, cam, v3(std::cos(orb) * 2.1f, 0.35f, std::sin(orb) * 2.1f), 0.35f,
               orb * 2.0f, orb * 1.2f, rgb(230, 160, 60));

    // Painter's algorithm: farthest triangles first.
    std::sort(tris.begin(), tris.end(),
              [](const GpuTri& a, const GpuTri& b) { return a.z > b.z; });

    std::vector<SDL_Vertex> verts;
    verts.reserve(tris.size() * 3);
    for (const auto& t : tris) {
        verts.push_back(t.v[0]);
        verts.push_back(t.v[1]);
        verts.push_back(t.v[2]);
    }
    if (!verts.empty()) {
        SDL_RenderGeometry(r, nullptr, verts.data(), static_cast<int>(verts.size()), nullptr, 0);
    }
}

// Draw the complete top screen (gradient, header strip and 3D scene) directly
// into `dst`. The caller is responsible for setting a clip rect if needed.
static void gpuDrawTopScreen(SDL_Renderer* r, const SDL_Rect& dst, uint32_t topTint,
                             uint32_t bottomTint, const unsigned char* header,
                             size_t headerLen, const Camera& cam, float time) {
    SDL_Color c0 = gpuColor(topTint);
    SDL_Color c1 = gpuColor(bottomTint);
    SDL_Vertex bg[4] = {
        {{static_cast<float>(dst.x), static_cast<float>(dst.y)}, c0, {0.0f, 0.0f}},
        {{static_cast<float>(dst.x + dst.w), static_cast<float>(dst.y)}, c0, {0.0f, 0.0f}},
        {{static_cast<float>(dst.x + dst.w), static_cast<float>(dst.y + dst.h)}, c1,
         {0.0f, 0.0f}},
        {{static_cast<float>(dst.x), static_cast<float>(dst.y + dst.h)}, c1, {0.0f, 0.0f}},
    };
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, nullptr, bg, 4, idx, 6);

    if (headerLen >= 0x120) {
        int cellW = dst.w / 32;
        int cellH = (dst.h * 10) / 240;
        if (cellW < 1) cellW = 1;
        if (cellH < 1) cellH = 1;
        for (int i = 0; i < 32; i++) {
            int v = header[0x100 + i];
            SDL_SetRenderDrawColor(r, static_cast<Uint8>(v), static_cast<Uint8>(v),
                                   static_cast<Uint8>(v), 255);
            SDL_Rect cell = {dst.x + i * cellW, dst.y, cellW - 1, cellH};
            SDL_RenderFillRect(r, &cell);
        }
    }

    gpuDrawTestScene(r, dst, cam, time);
}
