#include "Globals.h"

// ---------------- Fading touch markers ----------------
// Each dot snapshots the actual canvas pixels under it before drawing, and
// blends toward THAT saved background (not toward an assumed black) as it
// fades - so the final state is a pixel-exact restore, not a guess. Note:
// if the real content under a dot changes mid-fade (e.g. a graph redraw
// happens underneath it), the snapshot is stale for that one dot's
// lifetime - but the very next graph/clock/text redraw of that area will
// immediately overwrite it correctly, so it's a self-healing, sub-100ms
// visual glitch at worst rather than a permanent artifact.
static const uint32_t FADE_DURATION_MS = 500;
static const int8_t   FADE_RADIUS = 5;
static const int8_t   FADE_BOX = 2 * FADE_RADIUS + 1; // must match FadeDot::snapshot size (121) in Globals.h

FadeDot fadeDots[MAX_FADE_DOTS];

void restoreFadeDot(FadeDot &d) {
    for (int8_t dy = -FADE_RADIUS; dy <= FADE_RADIUS; dy++) {
        for (int8_t dx = -FADE_RADIUS; dx <= FADE_RADIUS; dx++) {
            if (dx * dx + dy * dy > FADE_RADIUS * FADE_RADIUS) continue;
            int16_t px = d.x + dx, py = d.y + dy;
            if (px < 0 || px >= LCD_WIDTH || py < 0 || py >= CANVAS_H) continue;
            canvas.drawPixel(px, py, d.snapshot[(dy + FADE_RADIUS) * FADE_BOX + (dx + FADE_RADIUS)]);
        }
    }
    blitCanvasRows(d.y - FADE_RADIUS, d.y + FADE_RADIUS);
}

void addFadeDot(int16_t cx, int16_t cy) {
    static uint8_t nextSlot = 0;
    FadeDot &d = fadeDots[nextSlot];
    if (d.active) restoreFadeDot(d); // don't orphan a still-fading dot when its slot is reused
    d.x = cx; d.y = cy; d.startedAt = millis(); d.active = true;
    for (int8_t dy = -FADE_RADIUS; dy <= FADE_RADIUS; dy++) {
        for (int8_t dx = -FADE_RADIUS; dx <= FADE_RADIUS; dx++) {
            int16_t px = cx + dx, py = cy + dy;
            uint16_t bg = ST77XX_BLACK;
            if (px >= 0 && px < LCD_WIDTH && py >= 0 && py < CANVAS_H) bg = canvas.getPixel(px, py);
            d.snapshot[(dy + FADE_RADIUS) * FADE_BOX + (dx + FADE_RADIUS)] = bg;
        }
    }
    nextSlot = (nextSlot + 1) % MAX_FADE_DOTS;
}

static uint16_t lerpColor565(uint16_t from, uint16_t to, float t) {
    uint8_t fr = (from >> 11) & 0x1F, fg = (from >> 5) & 0x3F, fb = from & 0x1F;
    uint8_t tr = (to >> 11) & 0x1F,   tg = (to >> 5) & 0x3F,   tb = to & 0x1F;
    uint8_t r = fr + (int16_t)((tr - fr) * t);
    uint8_t g = fg + (int16_t)((tg - fg) * t);
    uint8_t b = fb + (int16_t)((tb - fb) * t);
    return (r << 11) | (g << 5) | b;
}

void updateFadeDots() {
    uint32_t now = millis();
    for (uint8_t i = 0; i < MAX_FADE_DOTS; i++) {
        if (!fadeDots[i].active) continue;
        uint32_t elapsed = now - fadeDots[i].startedAt;
        if (elapsed >= FADE_DURATION_MS) {
            restoreFadeDot(fadeDots[i]); // exact pixel restore, not an assumed-black fill
            fadeDots[i].active = false;
            continue;
        }
        float t = (float)elapsed / FADE_DURATION_MS; // 0 = fresh yellow, 1 = fully restored
        for (int8_t dy = -FADE_RADIUS; dy <= FADE_RADIUS; dy++) {
            for (int8_t dx = -FADE_RADIUS; dx <= FADE_RADIUS; dx++) {
                if (dx * dx + dy * dy > FADE_RADIUS * FADE_RADIUS) continue;
                int16_t px = fadeDots[i].x + dx, py = fadeDots[i].y + dy;
                if (px < 0 || px >= LCD_WIDTH || py < 0 || py >= CANVAS_H) continue;
                uint16_t bg = fadeDots[i].snapshot[(dy + FADE_RADIUS) * FADE_BOX + (dx + FADE_RADIUS)];
                canvas.drawPixel(px, py, lerpColor565(ST77XX_YELLOW, bg, t));
            }
        }
        blitCanvasRows(fadeDots[i].y - FADE_RADIUS, fadeDots[i].y + FADE_RADIUS);
    }
}
