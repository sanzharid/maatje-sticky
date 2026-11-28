#include "PetArt.h"

#include <algorithm>
#include <cmath>

namespace pet::art {

namespace {

void row(const GfxRenderer& r, const int x, const int y, const int w, const Color color) {
  if (w <= 0) return;
  switch (color) {
    case Color::Black:
      r.fillRect(x, y, w, 1, true);
      break;
    case Color::White:
      r.fillRect(x, y, w, 1, false);
      break;
    default:
      r.fillRectDither(x, y, w, 1, color);
      break;
  }
}

int stageIndex(const Stage stage) {
  switch (stage) {
    case Stage::Kid:
      return 1;
    case Stage::Teen:
      return 2;
    case Stage::Champ:
      return 3;
    default:
      return 0;
  }
}

sprites::Pose poseFor(const Face face) {
  switch (face) {
    case Face::Sad:
      return sprites::Sad;
    case Face::Sleepy:
      return sprites::Sleepy;
    case Face::Asleep:
      return sprites::Asleep;
    case Face::Excited:
    case Face::Love:
      return sprites::Excited;
    case Face::Eating:
      return sprites::Eating;
    case Face::Happy:
    case Face::Okay:
      break;
  }
  return sprites::Happy;
}

}  // namespace

void draw(const GfxRenderer& r, const Sprite& sprite, const int x, const int y) {
  const int w = sprite.width;
  const int total = w * sprite.height;
  const uint8_t* p = sprite.data;
  int pos = 0;
  while (pos < total) {
    const uint8_t b = *p++;
    const int state = b >> 6;
    int run = (b & 0x3F) + 1;
    if (state == 0) {
      pos += run;
      continue;
    }
    // A run may continue onto the next rows.
    while (run > 0 && pos < total) {
      const int px = pos % w;
      const int n = std::min(run, w - px);
      r.fillRect(x + px, y + pos / w, n, 1, state == 2);
      pos += n;
      run -= n;
    }
  }
}

void drawStanding(const GfxRenderer& r, const Sprite& sprite, const int cx, const int bottomY) {
  draw(r, sprite, cx - sprite.width / 2, bottomY - sprite.height);
}

void drawCentered(const GfxRenderer& r, const Sprite& sprite, const int cx, const int cy) {
  draw(r, sprite, cx - sprite.width / 2, cy - sprite.height / 2);
}

const Sprite& pet(const Stage stage, const Face face) { return sprites::kPets[stageIndex(stage)][poseFor(face)]; }

const Sprite& petSmall(const Stage stage, const Face face) {
  sprites::SmallPose pose = sprites::SmallHappy;
  if (face == Face::Sad) pose = sprites::SmallSad;
  if (face == Face::Excited || face == Face::Love) pose = sprites::SmallExcited;
  return sprites::kPetsSmall[stageIndex(stage)][pose];
}

const Sprite& egg(const int cracks) { return sprites::kEggs[std::clamp(cracks, 0, 3)]; }

const Sprite& icon(const sprites::Icon id) { return sprites::kIcons[id]; }

void fillEllipse(const GfxRenderer& r, const int cx, const int cy, const int rx, const int ry, const Color color) {
  if (rx <= 0 || ry <= 0) return;
  for (int dy = -ry; dy <= ry; ++dy) {
    const float t = static_cast<float>(dy) / static_cast<float>(ry);
    const int half = static_cast<int>(std::lround(static_cast<float>(rx) * std::sqrt(std::max(0.0f, 1.0f - t * t))));
    row(r, cx - half, cy + dy, 2 * half + 1, color);
  }
}

void ring(const GfxRenderer& r, const int cx, const int cy, const int rx, const int ry, const int width) {
  fillEllipse(r, cx, cy, rx, ry, Color::Black);
  fillEllipse(r, cx, cy, rx - width, ry - width, Color::White);
}

void zzz(const GfxRenderer& r, const int x, const int y, const int size) {
  int s = std::max(8, size);
  int px = x;
  int py = y;
  for (int i = 0; i < 3; ++i) {
    r.drawLine(px, py, px + s, py, 3, true);
    r.drawLine(px + s, py, px, py + s, 3, true);
    r.drawLine(px, py + s, px + s, py + s, 3, true);
    px += s + s / 3;
    py -= s;
    s = s * 3 / 4;
  }
}

void ball(const GfxRenderer& r, const int cx, const int cy, const int radius) {
  const int rad = std::max(5, radius);
  ring(r, cx, cy, rad, rad, std::max(2, rad / 6));
  const int p = rad * 2 / 5;
  int xs[5];
  int ys[5];
  for (int i = 0; i < 5; ++i) {
    const float a = -1.5707963f + static_cast<float>(i) * 1.2566371f;
    xs[i] = cx + static_cast<int>(std::lround(std::cos(a) * p));
    ys[i] = cy + static_cast<int>(std::lround(std::sin(a) * p));
  }
  r.fillPolygon(xs, ys, 5, true);
  for (int i = 0; i < 5; ++i) {
    const float a = -1.5707963f + static_cast<float>(i) * 1.2566371f;
    r.drawLine(xs[i], ys[i], cx + static_cast<int>(std::lround(std::cos(a) * rad)),
               cy + static_cast<int>(std::lround(std::sin(a) * rad)), 2, true);
  }
}

void goal(const GfxRenderer& r, const int x, const int y, const int width, const int height) {
  const int post = std::max(6, width / 40);
  for (int nx = x + post + 14; nx < x + width - post; nx += 18) r.drawLine(nx, y + post, nx, y + height, 1, true);
  for (int ny = y + post + 14; ny < y + height; ny += 18) r.drawLine(x + post, ny, x + width - post, ny, 1, true);
  r.fillRect(x, y, width, post, true);
  r.fillRect(x, y, post, height, true);
  r.fillRect(x + width - post, y, post, height, true);
}

}  // namespace pet::art
