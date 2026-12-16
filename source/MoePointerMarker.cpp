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


#include <MessageRunner.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>
#include "MoeBubbleWindow.h"
#include "MoePointerMarker.h"


static const uint32 kMsgShowAt = 'MpSa';
static const uint32 kMsgHide = 'MpHd';
static const uint32 kMsgTick = 'MpTk';

static const float kFrameSize = 44;      // outer size of the square
static const float kThickness = 4;
static const int32 kBlinks = 6;          // visibility toggles at the start
static const bigtime_t kTickInterval = 250000;
static const bigtime_t kLifetime = 10000000;  // 10 s

static const rgb_color kMarkerColor = {230, 40, 40, 255};

static MoePointerMarker* sMarker = NULL;


MoePointerMarker*
MoePointerMarker::Marker(void)
{
  if (sMarker == NULL) {
    sMarker = new MoePointerMarker();
    sMarker->Run();
  }
  return sMarker;
}


MoePointerMarker::MoePointerMarker(void)
  : BLooper("MoePointerMarker"),
    fVisible(false),
    fBlinksLeft(0),
    fShownAt(0),
    fTimer(NULL)
{
  for (int32 i = 0; i < 4; i++) {
    BWindow* bar = new BWindow(BRect(0, 0, 10, 10), "Moe marker",
      B_NO_BORDER_WINDOW_LOOK, B_FLOATING_ALL_WINDOW_FEEL,
      B_AVOID_FOCUS | B_NOT_MOVABLE | B_NOT_RESIZABLE | B_NOT_ZOOMABLE
      | B_NOT_MINIMIZABLE | B_NOT_CLOSABLE);
    BView* view = new BView(bar->Bounds(), "bar", B_FOLLOW_ALL, 0);
    view->SetViewColor(kMarkerColor);
    bar->AddChild(view);
    bar->Hide();
    bar->Show();   // starts the window thread; it stays hidden
    fBars[i] = bar;
  }
}


MoePointerMarker::~MoePointerMarker(void)
{
  _StopTimer();
  for (int32 i = 0; i < 4; i++) {
    if (fBars[i]->Lock())
      fBars[i]->Quit();
  }
  sMarker = NULL;
}


void
MoePointerMarker::ShowAt(BPoint screenPoint)
{
  BMessage msg(kMsgShowAt);
  msg.AddPoint("point", screenPoint);
  PostMessage(&msg);
}


void
MoePointerMarker::HideMarker(void)
{
  PostMessage(kMsgHide);
}


void
MoePointerMarker::_Place(BPoint point)
{
  // Keep the whole frame on screen
  BRect screen = BScreen().Frame();
  float half = kFrameSize / 2;
  if (point.x - half < screen.left) point.x = screen.left + half;
  if (point.x + half > screen.right) point.x = screen.right - half;
  if (point.y - half < screen.top) point.y = screen.top + half;
  if (point.y + half > screen.bottom) point.y = screen.bottom - half;

  BRect outer(point.x - half, point.y - half,
              point.x + half, point.y + half);
  BRect frames[4] = {
    BRect(outer.left, outer.top, outer.right, outer.top + kThickness - 1),
    BRect(outer.left, outer.bottom - kThickness + 1, outer.right,
          outer.bottom),
    BRect(outer.left, outer.top + kThickness, outer.left + kThickness - 1,
          outer.bottom - kThickness),
    BRect(outer.right - kThickness + 1, outer.top + kThickness,
          outer.right, outer.bottom - kThickness)
  };

  for (int32 i = 0; i < 4; i++) {
    if (!fBars[i]->Lock())
      continue;
    fBars[i]->MoveTo(frames[i].LeftTop());
    fBars[i]->ResizeTo(frames[i].Width(), frames[i].Height());
    fBars[i]->Unlock();
  }
}


void
MoePointerMarker::_SetVisible(bool visible)
{
  if (visible == fVisible)
    return;
  fVisible = visible;
  for (int32 i = 0; i < 4; i++) {
    if (!fBars[i]->Lock())
      continue;
    if (visible)
      fBars[i]->Show();
    else
      fBars[i]->Hide();
    fBars[i]->Unlock();
  }
}


void
MoePointerMarker::_StopTimer(void)
{
  delete fTimer;
  fTimer = NULL;
}


void
MoePointerMarker::MessageReceived(BMessage* msg)
{
  switch (msg->what) {
    case kMsgShowAt:
    {
      BPoint point;
      if (msg->FindPoint("point", &point) != B_OK)
        break;
      _SetVisible(false);
      _Place(point);
      _SetVisible(true);
      fBlinksLeft = kBlinks;
      fShownAt = system_time();
      _StopTimer();
      BMessage tick(kMsgTick);
      fTimer = new BMessageRunner(BMessenger(this), &tick, kTickInterval);
      break;
    }

    case kMsgTick:
    {
      if (system_time() - fShownAt > kLifetime) {
        _StopTimer();
        _SetVisible(false);
        MoeBubbleWindow* bubble = MoeBubbleWindow::WindowIfExists();
        if (bubble != NULL)
          bubble->ClearAvoidPoint();
      } else if (fBlinksLeft > 0) {
        fBlinksLeft--;
        // Ends visible: kBlinks is even
        _SetVisible(!fVisible);
      }
      break;
    }

    case kMsgHide:
      _StopTimer();
      _SetVisible(false);
      break;

    default:
      BLooper::MessageReceived(msg);
      break;
  }
}
