// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Hand-rendered shape of the chat bubble
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#include "MoeBubbleShape.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>


namespace {

struct Shape {
  BRect body;
  const BPoint* tail;
  float radius;

  bool InRoundRect(float px, float py, float dx = 0, float dy = 0) const
  {
    float l = body.left + dx, t = body.top + dy;
    float r = body.right + dx, b = body.bottom + dy;
    if (px < l || px > r || py < t || py > b)
      return false;
    float cx = px < l + radius ? l + radius
             : (px > r - radius ? r - radius : px);
    float cy = py < t + radius ? t + radius
             : (py > b - radius ? b - radius : py);
    float ex = px - cx, ey = py - cy;
    return ex * ex + ey * ey <= radius * radius;
  }

  bool InTail(float px, float py) const
  {
    if (tail == NULL)
      return false;
    const BPoint* p = tail;
    float d1 = (px - p[1].x) * (p[0].y - p[1].y)
             - (p[0].x - p[1].x) * (py - p[1].y);
    float d2 = (px - p[2].x) * (p[1].y - p[2].y)
             - (p[1].x - p[2].x) * (py - p[2].y);
    float d3 = (px - p[0].x) * (p[2].y - p[0].y)
             - (p[2].x - p[0].x) * (py - p[0].y);
    bool neg = d1 < 0 || d2 < 0 || d3 < 0;
    bool pos = d1 > 0 || d2 > 0 || d3 > 0;
    return !(neg && pos);
  }

  bool In(float px, float py) const
  {
    return InRoundRect(px, py) || InTail(px, py);
  }
};

}  // namespace


void
moe_render_bubble_shape(uint8* bits, int32 bpr, int32 width, int32 height,
                        BRect body, const BPoint* tail, float cornerRadius,
                        float shadow, int samples)
{
  Shape shape = { body, tail, cornerRadius };
  const float kShadowAlpha = 40 / 255.0f;
  const float kGrey = 180, kWhite = 255;
  if (samples < 1)
    samples = 1;

  // Pixels well inside the body are plain white
  BRect solid = body.InsetByCopy(cornerRadius + 2, 3);
  BRect solid2 = body.InsetByCopy(3, cornerRadius + 2);

  // Pixels that touch neither the body, its shadow nor the tail are
  // clear: no need to sample them (most of the tail's side)
  BRect reach = body;
  reach.right += shadow;
  reach.bottom += shadow;
  BRect tailBox;
  if (tail != NULL) {
    tailBox.Set(tail[0].x, tail[0].y, tail[0].x, tail[0].y);
    for (int i = 1; i < 3; i++) {
      if (tail[i].x < tailBox.left) tailBox.left = tail[i].x;
      if (tail[i].x > tailBox.right) tailBox.right = tail[i].x;
      if (tail[i].y < tailBox.top) tailBox.top = tail[i].y;
      if (tail[i].y > tailBox.bottom) tailBox.bottom = tail[i].y;
    }
  }

  // Along the straight parts of the edges, away from the corners and the
  // tail, a pixel only depends on its distance to the edge: the top and
  // bottom bands repeat the same value along a row, the left and right
  // bands down a column. Compute it once and copy it. The margins keep
  // the shadow's corners and the +-1 border test out of these zones.
  BRect slack = tail != NULL ? tailBox.InsetByCopy(-3, -3) : BRect();
  float spanL = body.left + cornerRadius + shadow + 1;
  float spanR = body.right - cornerRadius - 1;
  float spanT = body.top + cornerRadius + shadow + 1;
  float spanB = body.bottom - cornerRadius - 1;
  uint32* column = (uint32*)calloc(width, sizeof(uint32));
  bool* columnSet = (bool*)calloc(width, sizeof(bool));

  const float n = samples * samples;
  for (int32 y = 0; y < height; y++) {
    uint8* row = bits + y * bpr;
    bool rowInReach = y + 1 > reach.top && y < reach.bottom;
    bool rowInTail = tail != NULL && y + 1 > tailBox.top
                     && y < tailBox.bottom;
    if (!rowInReach && !rowInTail) {
      memset(row, 0, width * 4);
      continue;
    }

    bool rowStraight = y >= spanT && y + 1 <= spanB
      && !(tail != NULL && y + 1 > slack.top && y < slack.bottom);
    bool haveRowValue = false;
    uint32 rowValue = 0;

    // The white run of this row: pixels whose center is in solid or
    // solid2 (both contain the body's center, so this is one run)
    float cy = y + 0.5f;
    int32 runStart = width, runEnd = width;
    const BRect* runRects[2] = { &solid, &solid2 };
    for (int i = 0; i < 2; i++) {
      const BRect& r = *runRects[i];
      if (!r.IsValid() || cy < r.top || cy > r.bottom)
        continue;
      int32 x0 = (int32)ceilf(r.left - 0.5f);
      int32 x1 = (int32)floorf(r.right - 0.5f) + 1;
      if (x0 < 0) x0 = 0;
      if (x1 > width) x1 = width;
      if (x0 >= x1)
        continue;
      if (runStart == width) {
        runStart = x0;
        runEnd = x1;
      } else {
        if (x0 < runStart) runStart = x0;
        if (x1 > runEnd) runEnd = x1;
      }
    }

    for (int32 x = 0; x < width; x++) {
      uint8* px = row + x * 4;      // B_RGBA32: B, G, R, A
      if (x == runStart) {
        memset(px, 255, (runEnd - runStart) * 4);
        x = runEnd - 1;
        continue;
      }
#ifndef MOE_SHAPE_NO_REPEAT
      bool colStraight = x >= spanL && x + 1 <= spanR
        && !(tail != NULL && x + 1 > slack.left && x < slack.right);
      if (colStraight && haveRowValue) {
        memcpy(px, &rowValue, 4);
        continue;
      }
      if (rowStraight && columnSet[x]) {
        memcpy(px, &column[x], 4);
        continue;
      }
#endif
#ifndef MOE_SHAPE_NO_REJECT
      bool near = (rowInReach && x + 1 > reach.left && x < reach.right)
        || (rowInTail && x + 1 > tailBox.left && x < tailBox.right);
      if (!near) {
        px[0] = px[1] = px[2] = px[3] = 0;
        continue;
      }
#endif

      int fill = 0, inner = 0, shade = 0;
      for (int sy = 0; sy < samples; sy++) {
        for (int sx = 0; sx < samples; sx++) {
          float fx = x + (sx + 0.5f) / samples;
          float fy = y + (sy + 0.5f) / samples;
          if (shape.In(fx, fy)) {
            fill++;
            // Inside by more than the 1 px border?
            if (shape.In(fx - 1, fy) && shape.In(fx + 1, fy)
                && shape.In(fx, fy - 1) && shape.In(fx, fy + 1))
              inner++;
          } else if (shape.InRoundRect(fx, fy, shadow, shadow)) {
            shade++;
          }
        }
      }

      float fillA = fill / n;
      float alpha = fillA + shade / n * kShadowAlpha;  // no overlap
      if (alpha <= 0) {
        px[0] = px[1] = px[2] = px[3] = 0;
      } else {
        // Not premultiplied: the color of the covered part only
        float grey = fill > 0
          ? (inner * kWhite + (fill - inner) * kGrey) / fill : 0;
        uint8 v = (uint8)(grey * fillA / alpha + 0.5f);  // shadow: black
        px[0] = px[1] = px[2] = v;
        px[3] = (uint8)(alpha * 255 + 0.5f);
      }
#ifndef MOE_SHAPE_NO_REPEAT
      bool colStraight2 = x >= spanL && x + 1 <= spanR
        && !(tail != NULL && x + 1 > slack.left && x < slack.right);
      if (colStraight2) {
        memcpy(&rowValue, px, 4);
        haveRowValue = true;
      }
      if (rowStraight) {
        memcpy(&column[x], px, 4);
        columnSet[x] = true;
      }
#endif
    }
  }

  free(column);
  free(columnSet);
}
