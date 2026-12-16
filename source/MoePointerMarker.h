// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  On-screen marker for the point_at tool
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//


#ifndef MOE_POINTER_MARKER_H
#define MOE_POINTER_MARKER_H


#include <Looper.h>
#include <Point.h>


class BMessageRunner;
class BWindow;


// Draws a square frame around a screen point with four thin windows:
// the middle stays empty, so the target remains visible and clickable
// and no background has to be copied. The frame blinks a few times,
// then stays until it times out or Hide() is called.
class MoePointerMarker : public BLooper
{
public:
  static MoePointerMarker* Marker(void);

  void ShowAt(BPoint screenPoint);
  void HideMarker(void);

protected:
  virtual void MessageReceived(BMessage* msg);

private:
  MoePointerMarker(void);
  virtual ~MoePointerMarker(void);

  void _Place(BPoint point);
  void _SetVisible(bool visible);
  void _StopTimer(void);

  BWindow*        fBars[4];
  bool            fVisible;
  int32           fBlinksLeft;
  bigtime_t       fShownAt;
  BMessageRunner* fTimer;
};


#endif
