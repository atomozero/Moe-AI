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

#ifndef MOE_BUBBLE_SHAPE_H
#define MOE_BUBBLE_SHAPE_H

#include <Point.h>
#include <Rect.h>
#include <SupportDefs.h>

// Renders the chat bubble into a B_RGBA32 buffer (not premultiplied):
// a white rounded body with an optional tail, a 1 px grey border and a
// soft shadow, antialiased in grayscale by taking samples x samples
// points per edge pixel.
//
// Coordinates are continuous: pixel (x, y) covers [x, x+1) x [y, y+1).
// body: the body rectangle; tail: its three points, or NULL.
void moe_render_bubble_shape(uint8* bits, int32 bytesPerRow, int32 width,
                             int32 height, BRect body, const BPoint* tail,
                             float cornerRadius, float shadow,
                             int samples);

#endif // MOE_BUBBLE_SHAPE_H
