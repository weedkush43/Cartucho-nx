#include "CartridgeSlotView.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace xciflow {
namespace {

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

inline nxui::Color resolveAccent(const nxui::Color& in) {
    if (in.a <= 0.01f) return CartridgeSlotView::defaultAccent();
    return nxui::Color(
        std::clamp(in.r, 0.f, 1.f),
        std::clamp(in.g, 0.f, 1.f),
        std::clamp(in.b, 0.f, 1.f),
        1.f);
}

inline nxui::Color mixWhite(const nxui::Color& c, float t, float alpha) {
    t = std::clamp(t, 0.f, 1.f);
    return nxui::Color(
        c.r + (1.f - c.r) * t,
        c.g + (1.f - c.g) * t,
        c.b + (1.f - c.b) * t,
        alpha);
}

// Draws a smooth polyline with rounded joints (small circles at intermediate points)
// so glowing neon edges never show miter gaps or sharp kinks at corners.
[[maybe_unused]] void drawPolyline(nxui::Renderer& r, const nxui::Vec2* pts, int count,
                  const nxui::Color& col, float thickness) {
    if (count < 2 || col.a <= 0.002f || thickness <= 0.f) return;
    const float halfT = thickness * 0.5f;
    for (int i = 0; i < count - 1; ++i) {
        r.drawLine(pts[i], pts[i + 1], col, thickness);
    }
    for (int i = 0; i < count; ++i) {
        r.drawCircle(pts[i], halfT, col, 10);
    }
}

// Builds the perspective U-shaped front/side rim with smooth rounded front corners:
//   back-left -> angled left side -> rounded front-left -> front edge ->
//   rounded front-right -> angled right side -> back-right
[[maybe_unused]] int buildFrontRimPoints(const CartridgeSlotView::Layout& L, std::array<nxui::Vec2, 16>& out) {
    const float cx = L.centerX;
    const float topY = L.backY;
    const float botY = L.frontY;
    const float topHW = L.backHalfW;
    const float botHW = L.frontHalfW;
    const float r = std::min(L.cornerR, (botY - topY) * 0.42f);

    const float dx = botHW - topHW;
    const float dy = std::max(1.f, botY - topY);
    const float sideLen = std::sqrt(dx * dx + dy * dy);
    const float ux = dx / sideLen; // unit vector pointing down-outward along side
    const float uy = dy / sideLen;

    const nxui::Vec2 blCorner{cx - botHW, botY};
    const nxui::Vec2 blIn{blCorner.x + ux * r, blCorner.y - uy * r};
    const nxui::Vec2 blOut{blCorner.x + r, botY};

    const nxui::Vec2 brCorner{cx + botHW, botY};
    const nxui::Vec2 brIn{brCorner.x - r, botY};
    const nxui::Vec2 brOut{brCorner.x - ux * r, brCorner.y - uy * r};

    auto quadBezier = [](const nxui::Vec2& p0, const nxui::Vec2& p1, const nxui::Vec2& p2, float t) {
        const float u = 1.f - t;
        return nxui::Vec2{
            u * u * p0.x + 2.f * u * t * p1.x + t * t * p2.x,
            u * u * p0.y + 2.f * u * t * p1.y + t * t * p2.y,
        };
    };

    int n = 0;
    out[n++] = {cx - topHW, topY};
    out[n++] = blIn;
    out[n++] = quadBezier(blIn, blCorner, blOut, 0.33f);
    out[n++] = quadBezier(blIn, blCorner, blOut, 0.67f);
    out[n++] = blOut;
    out[n++] = brIn;
    out[n++] = quadBezier(brIn, brCorner, brOut, 0.33f);
    out[n++] = quadBezier(brIn, brCorner, brOut, 0.67f);
    out[n++] = brOut;
    out[n++] = {cx + topHW, topY};
    return n;
}

[[maybe_unused]] void drawFilledTrapezoid(nxui::Renderer& r, float cx, float topY, float botY,
                         float topHW, float botHW, const nxui::Color& col) {
    if (col.a <= 0.002f) return;
    const nxui::Vec2 tl{cx - topHW, topY};
    const nxui::Vec2 tr{cx + topHW, topY};
    const nxui::Vec2 br{cx + botHW, botY};
    const nxui::Vec2 bl{cx - botHW, botY};
    r.drawTriangle(tl, tr, br, col);
    r.drawTriangle(tl, br, bl, col);
}

} // namespace

// ---------------------------------------------------------------------------
// SlotParticlePool (zero-allocation fixed object pool)
// ---------------------------------------------------------------------------

float SlotParticlePool::nextRand01() {
    std::uint32_t x = m_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rng = x ? x : 0xA341316Cu;
    return static_cast<float>(m_rng & 0x00FFFFFFu) * (1.f / 16777216.f);
}

void SlotParticlePool::clear() {
    for (auto& pt : m_pool) {
        pt.active = false;
    }
    m_activeCount = 0;
}

void SlotParticlePool::emitBurst(float centerX, float cutY, float cartW, float scaleY,
                                 const nxui::Color& accent, int count) {
    const nxui::Color col = resolveAccent(accent);
    const int spawnN = std::clamp(count, 25, std::min(40, kCapacity));
    const float halfSpan = std::max(40.f, cartW * 0.50f);

    // Clear previous burst cleanly so rapid re-triggers never stack or double-allocate
    clear();

    for (int i = 0; i < spawnN; ++i) {
        Particle& pt = m_pool[static_cast<std::size_t>(i)];

        // Stratified horizontal placement across the slot mouth with organic jitter
        // so particles fan symmetrically upward and outward to both sides in a clean arc.
        const float baseU = (spawnN > 1)
            ? (2.f * (static_cast<float>(i) + 0.5f) / static_cast<float>(spawnN) - 1.f)
            : 0.f;
        const float jitterU = (nextRand01() - 0.5f) * 0.22f;
        const float u = std::clamp(baseU + jitterU, -1.04f, 1.04f);

        pt.active = true;
        pt.x = centerX + u * halfSpan;
        pt.y = cutY + (nextRand01() - 0.5f) * 6.f * scaleY;

        // Fan outward laterally proportional to u, with strong upward fountain impulse
        const float sideSpeed = (92.f + 98.f * nextRand01()) * scaleY;
        const float randVx = (nextRand01() - 0.5f) * 58.f * scaleY;
        pt.vx = u * sideSpeed + randVx;

        // Arc profile: highest near the middle/inner rim, sweeping outward at the flanks
        const float archBoost = 1.f - 0.30f * std::abs(u);
        pt.vy = -(138.f + 148.f * nextRand01()) * archBoost * scaleY;

        pt.age = 0.f;
        pt.life = 0.66f + 0.24f * nextRand01(); // ~0.78s average fade-out
        pt.radius = (2.0f + 2.3f * nextRand01()) * scaleY;
        pt.coreMix = (nextRand01() < 0.35f) ? (0.45f + 0.30f * nextRand01()) : (0.12f + 0.18f * nextRand01());
        pt.color = col;
    }
    m_activeCount = spawnN;
}

void SlotParticlePool::update(float dt) {
    if (m_activeCount <= 0 || dt <= 0.f) return;
    const float clampedDt = std::min(dt, 0.05f);
    const float drag = std::exp(-1.75f * clampedDt);
    constexpr float kGravity = 290.f;

    int alive = 0;
    for (auto& pt : m_pool) {
        if (!pt.active) continue;
        pt.age += clampedDt;
        if (pt.age >= pt.life) {
            pt.active = false;
            continue;
        }
        pt.vx *= drag;
        pt.vy += kGravity * clampedDt;
        pt.x += pt.vx * clampedDt;
        pt.y += pt.vy * clampedDt;
        ++alive;
    }
    m_activeCount = alive;
}

void SlotParticlePool::draw(nxui::Renderer& r, const nxui::Texture* glowTex, float alpha) const {
    if (m_activeCount <= 0 || alpha <= 0.01f) return;

    for (const auto& pt : m_pool) {
        if (!pt.active) continue;
        const float t = std::clamp(pt.age / std::max(0.05f, pt.life), 0.f, 1.f);
        const float fadeIn = std::clamp(pt.age / 0.045f, 0.f, 1.f);
        const float fadeOut = std::pow(1.f - t, 1.65f);
        const float a = fadeIn * fadeOut * alpha;
        if (a <= 0.008f) continue;

        const float rad = pt.radius * (1.f - 0.50f * t);
        if (rad <= 0.3f) continue;

        // Soft luminous outer halo (uses precomputed radial texture when available for silky glow)
        if (glowTex && glowTex->valid()) {
            const float haloSz = rad * 7.2f;
            r.drawTexture(glowTex,
                          {pt.x - haloSz * 0.5f, pt.y - haloSz * 0.5f, haloSz, haloSz},
                          pt.color.withAlpha(0.55f * a));
        } else {
            r.drawCircle({pt.x, pt.y}, rad * 2.4f, pt.color.withAlpha(0.28f * a), 12);
        }

        // Crisp glowing particle body + hot white-tinted spark center
        r.drawCircle({pt.x, pt.y}, rad, mixWhite(pt.color, pt.coreMix, 0.94f * a), 12);
        r.drawCircle({pt.x, pt.y}, rad * 0.48f, mixWhite(pt.color, 0.78f, 0.92f * a), 10);
    }
}

// ---------------------------------------------------------------------------
// CartridgeSlotView — Cartucho-nx edition
// The cartridge no longer drops into a floor dock: the top edge of a
// Nintendo Switch OLED (Splatoon 3 Edition) rises from the bottom of the
// screen, its game-card flap opens, and the cartridge slides vertically into
// the top reader like on real hardware. On seating: click, green glow, and
// "INSERTADO" shown on the console's own screen.
// ---------------------------------------------------------------------------

namespace {

// Splatoon 3 Edition Joy-Con palette (left: navy -> purple, right: yellow -> green)
const nxui::Color kLeftTop   (0.10f, 0.17f, 0.58f, 1.f);
const nxui::Color kLeftBot   (0.52f, 0.17f, 0.80f, 1.f);
const nxui::Color kRightTop  (0.98f, 0.88f, 0.07f, 1.f);
const nxui::Color kRightBot  (0.25f, 0.87f, 0.36f, 1.f);
const nxui::Color kSeatGreen (0.30f, 1.00f, 0.52f, 1.f);

inline nxui::Color withA(const nxui::Color& c, float a) { return c.withAlpha(std::clamp(a, 0.f, 1.f)); }

struct ConsoleGeom {
    float sy;
    float topY;        // console top edge (moves up as the console rises)
    float bodyL, bodyR;
    float bottom;
    float jcW;
    float slotCX, slotHW;
};

ConsoleGeom consoleGeom(const CartridgeSlotView::Layout& L, float vis) {
    ConsoleGeom g{};
    g.sy = L.screenH / 720.f;
    const float rise = (1.f - vis) * (L.screenH - L.cutY + 60.f * g.sy);
    g.topY = L.cutY + rise;
    g.slotCX = L.centerX;
    g.slotHW = L.cartW * 0.5f + 10.f * g.sy;
    // Real Switch: the game-card reader sits on the right half of the top edge.
    g.bodyR = g.slotCX + g.slotHW + 78.f * g.sy;
    g.bodyL = g.bodyR - 800.f * g.sy;
    g.bottom = L.screenH + 40.f * g.sy;
    g.jcW = 104.f * g.sy;
    return g;
}

void drawJoyCon(nxui::Renderer& r, float x, float topY, float w, float bottom, float sy,
                const nxui::Color& top, const nxui::Color& bot, const nxui::Color& ink,
                bool left, float a) {
    const float rad = 44.f * sy;
    // Rounded outer cap in the top colour, then the gradient body below it.
    r.drawRoundedRect({x, topY, w, rad * 2.f}, withA(top, a), rad);
    if (left) r.drawRect({x + w - rad, topY, rad, rad * 2.f}, withA(top, a));
    else      r.drawRect({x, topY, rad, rad * 2.f}, withA(top, a));
    const float gTop = topY + rad;
    r.drawGradientRect({x, gTop, w, std::max(1.f, bottom - gTop)}, withA(top, a), withA(bot, a));

    // Ink splats (Splatoon graffiti feel)
    const float sx[5] = {0.22f, 0.70f, 0.40f, 0.80f, 0.15f};
    const float syy[5] = {0.55f, 0.95f, 1.45f, 1.80f, 2.20f};
    const float sr[5] = {7.f, 5.f, 9.f, 4.f, 6.f};
    for (int i = 0; i < 5; ++i) {
        const nxui::Vec2 c{x + w * sx[i], topY + rad * syy[i]};
        r.drawCircle(c, sr[i] * sy, withA(ink, 0.85f * a), 16);
        r.drawCircle({c.x + sr[i] * sy * 1.3f, c.y + sr[i] * sy * 0.9f}, sr[i] * 0.35f * sy, withA(ink, 0.8f * a), 10);
    }
    // White tag stroke
    r.drawLine({x + w * 0.25f, topY + rad * 0.9f}, {x + w * 0.55f, topY + rad * 1.25f},
               nxui::Color(1.f, 1.f, 1.f, 0.75f * a), 2.4f * sy);
    r.drawLine({x + w * 0.55f, topY + rad * 1.25f}, {x + w * 0.30f, topY + rad * 1.7f},
               nxui::Color(1.f, 1.f, 1.f, 0.75f * a), 2.4f * sy);

    const nxui::Color dark(0.08f, 0.08f, 0.09f, a);
    if (left) {
        // Left stick near the top
        const nxui::Vec2 st{x + w * 0.5f, topY + 78.f * sy};
        r.drawCircle(st, 24.f * sy, nxui::Color(0.f, 0.f, 0.f, 0.35f * a), 24);
        r.drawCircle(st, 20.f * sy, dark, 24);
        r.drawCircle(st, 13.f * sy, nxui::Color(0.15f, 0.15f, 0.17f, a), 24);
        // Minus button
        r.drawRect({x + w * 0.62f, topY + 30.f * sy, 14.f * sy, 4.f * sy}, dark);
    } else {
        // ABXY diamond
        const float cx = x + w * 0.5f, cy = topY + 72.f * sy, d = 17.f * sy, br = 8.f * sy;
        r.drawCircle({cx, cy - d}, br, dark, 16);
        r.drawCircle({cx, cy + d}, br, dark, 16);
        r.drawCircle({cx - d, cy}, br, dark, 16);
        r.drawCircle({cx + d, cy}, br, dark, 16);
        // Plus button
        r.drawRect({x + w * 0.22f, topY + 30.f * sy, 14.f * sy, 4.f * sy}, dark);
        r.drawRect({x + w * 0.22f + 5.f * sy, topY + 25.f * sy, 4.f * sy, 14.f * sy}, dark);
    }
}

} // namespace

CartridgeSlotView::Layout CartridgeSlotView::computeLayout(float screenW, float screenH,
                                                           float cartScreenW, float cartBottomY) {
    Layout L{};
    L.screenW = (screenW > 0.f) ? screenW : 1280.f;
    L.screenH = (screenH > 0.f) ? screenH : 720.f;
    const float sy = L.screenH / 720.f;

    L.centerX = L.screenW * 0.5f;
    L.cartW = cartScreenW;

    // The console's top edge (the reader mouth) is the clip line.
    L.cutY = std::min(cartBottomY + 6.f * sy, L.screenH * 0.836f);
    L.backY = L.cutY - 17.f * sy;
    L.frontY = L.cutY + 14.f * sy;

    const float halfCartW = cartScreenW * 0.5f;
    L.backHalfW = halfCartW + 13.f * sy;
    L.frontHalfW = halfCartW + 28.f * sy;
    L.cornerR = 8.5f * sy;
    // "INSERTADO" is drawn on the console's own screen
    L.labelY = L.cutY + 58.f * sy;
    return L;
}

void CartridgeSlotView::drawBack(nxui::Renderer& r, const DrawParams& p) const {
    const float vis = easeOutCubic(p.vis);
    if (vis <= 0.005f) return;

    const Layout& L = p.layout;
    const ConsoleGeom g = consoleGeom(L, vis);
    const float sy = g.sy;
    const nxui::Color acc = resolveAccent(p.accent);
    const float glowBase = std::clamp(p.glow, 0.f, 1.f);

    // Soft ambient bloom from the cover colour behind the reader
    if (p.glowTex && p.glowTex->valid()) {
        const float gw = g.slotHW * 3.4f;
        const float gh = 150.f * sy;
        r.drawTexture(p.glowTex, {g.slotCX - gw * 0.5f, g.topY - gh * 0.55f, gw, gh},
                      acc.withAlpha(std::min(0.5f, 0.30f * vis * (0.4f + 0.6f * glowBase))));
    }

    // Game-card flap: hinged at the top edge, tilts back and up as it opens.
    const float open = std::clamp(vis * 1.4f - 0.15f, 0.f, 1.f);
    if (open > 0.01f) {
        const float flapH = 22.f * sy * open;
        const float inset = 7.f * sy;
        const nxui::Vec2 bl{g.slotCX - g.slotHW, g.topY};
        const nxui::Vec2 br{g.slotCX + g.slotHW, g.topY};
        const nxui::Vec2 tr{g.slotCX + g.slotHW - inset, g.topY - flapH};
        const nxui::Vec2 tl{g.slotCX - g.slotHW + inset, g.topY - flapH};
        const nxui::Color flapCol(0.17f, 0.17f, 0.19f, 0.98f * vis);
        r.drawTriangle(bl, br, tr, flapCol);
        r.drawTriangle(bl, tr, tl, flapCol);
        r.drawLine(tl, tr, nxui::Color(0.38f, 0.38f, 0.42f, 0.9f * vis), 1.6f * sy);
    }
}

void CartridgeSlotView::drawFront(nxui::Renderer& r, const DrawParams& p) const {
    const float vis = easeOutCubic(p.vis);
    if (vis <= 0.005f) return;

    const Layout& L = p.layout;
    const ConsoleGeom g = consoleGeom(L, vis);
    const float sy = g.sy;
    const float flash = std::clamp(p.impactFlash, 0.f, 1.f);
    const float glowBase = std::clamp(p.glow, 0.f, 1.f);
    const float breath = p.mounting ? (0.6f + 0.4f * std::sin(p.timeSec * 6.5f)) : 1.f;
    const float a = vis;

    // 1. Joy-Con (behind the body edges)
    drawJoyCon(r, g.bodyL - g.jcW + 2.f * sy, g.topY, g.jcW, g.bottom, sy,
               kLeftTop, kLeftBot, kRightTop, true, a);
    drawJoyCon(r, g.bodyR - 2.f * sy, g.topY, g.jcW, g.bottom, sy,
               kRightTop, kRightBot, kLeftTop, false, a);

    // 2. OLED body + thin bezel screen
    r.drawRect({g.bodyL, g.topY, g.bodyR - g.bodyL, g.bottom - g.topY}, nxui::Color(0.085f, 0.085f, 0.095f, a));
    r.drawRect({g.bodyL, g.topY, g.bodyR - g.bodyL, 2.f * sy}, nxui::Color(0.24f, 0.24f, 0.27f, a));
    const float bez = 11.f * sy;
    const nxui::Rect screen{g.bodyL + bez, g.topY + bez, g.bodyR - g.bodyL - 2.f * bez, g.bottom - g.topY - bez};
    r.drawRect(screen, nxui::Color(0.012f, 0.012f, 0.016f, a));
    // faint glass reflection
    r.drawGradientRect({screen.x, screen.y, screen.width, 26.f * sy},
                       nxui::Color(1.f, 1.f, 1.f, 0.045f * a), nxui::Color(1.f, 1.f, 1.f, 0.f));

    // 3. Top-edge details: power + volume buttons (left), vent, reader (right)
    const nxui::Color btn(0.30f, 0.30f, 0.33f, a);
    r.drawRoundedRect({g.bodyL + 36.f * sy, g.topY - 4.f * sy, 28.f * sy, 5.f * sy}, btn, 2.f * sy);
    r.drawRoundedRect({g.bodyL + 76.f * sy, g.topY - 4.f * sy, 46.f * sy, 5.f * sy}, btn, 2.f * sy);
    for (int i = 0; i < 14; ++i) {
        const float vx = g.bodyL + 200.f * sy + i * 11.f * sy;
        r.drawRect({vx, g.topY + 2.f * sy, 6.f * sy, 2.f * sy}, nxui::Color(0.03f, 0.03f, 0.035f, a));
    }
    // Reader mouth (the cartridge disappears into this slit)
    r.drawRoundedRect({g.slotCX - g.slotHW, g.topY - 3.f * sy, g.slotHW * 2.f, 8.f * sy},
                      nxui::Color(0.01f, 0.01f, 0.012f, a), 2.f * sy);
    r.drawLine({g.slotCX - g.slotHW, g.topY + 5.f * sy}, {g.slotCX + g.slotHW, g.topY + 5.f * sy},
               nxui::Color(0.30f, 0.30f, 0.34f, 0.8f * a), 1.2f * sy);

    // 4. Seating light: green burst on the click, steady soft glow while mounted
    const float seat = std::min(1.f, 0.85f * flash + 0.22f * glowBase * breath);
    if (seat > 0.01f) {
        if (p.glowTex && p.glowTex->valid()) {
            const float gw = g.slotHW * (2.6f + 0.6f * flash);
            const float gh = (90.f + 40.f * flash) * sy;
            r.drawTexture(p.glowTex, {g.slotCX - gw * 0.5f, g.topY - gh * 0.5f, gw, gh},
                          withA(kSeatGreen, 0.75f * seat * a));
        } else {
            r.drawRect({g.slotCX - g.slotHW, g.topY - 6.f * sy, g.slotHW * 2.f, 12.f * sy},
                       withA(kSeatGreen, 0.35f * seat * a));
        }
        r.drawLine({g.slotCX - g.slotHW * 0.9f, g.topY - 1.f * sy}, {g.slotCX + g.slotHW * 0.9f, g.topY - 1.f * sy},
                   withA(mixWhite(kSeatGreen, 0.4f, 1.f), 0.9f * seat * a), 1.8f * sy);
    }

    // 5. "● INSERTADO" on the console screen, under the reader
    const float lblAlpha = std::clamp(p.labelAlpha, 0.f, 1.f) * vis;
    if (lblAlpha > 0.01f && p.labelFont) {
        static const std::string kInsertedText = "INSERTADO";
        const float textScale = 0.74f * sy;
        const nxui::Vec2 tsz = p.labelFont->measure(kInsertedText);
        const float textW = tsz.x * textScale;
        const float textH = tsz.y * textScale;
        const float dotR = 4.2f * sy;
        const float gap = 8.5f * sy;
        const float totalW = dotR * 2.f + gap + textW;
        const float startX = g.slotCX - totalW * 0.5f;
        const float labelY = g.topY + (L.labelY - L.cutY);
        const nxui::Vec2 dotPos{startX + dotR, labelY};
        r.drawCircle(dotPos, dotR * 2.5f, withA(kSeatGreen, 0.24f * lblAlpha), 16);
        r.drawCircle(dotPos, dotR, mixWhite(kSeatGreen, 0.25f, 0.98f * lblAlpha), 16);
        r.drawText(kInsertedText, {startX + dotR * 2.f + gap, labelY - textH * 0.5f}, p.labelFont,
                   nxui::Color(0.86f, 0.95f, 0.88f, 0.95f * lblAlpha), textScale);
    }
}

} // namespace xciflow
