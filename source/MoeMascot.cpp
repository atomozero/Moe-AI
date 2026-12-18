// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Copyright (C) 2001
//  Okada Jun (yun@be-in.org)
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, write to the Free Software
//  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
//
//  Moe is window sitter running on BeOS Intel and PPC,
//  originally designed and developed by Okada Jun in 2001.
//  http://www.be-in.org/~yun/
//


#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fs_attr.h>
#include <Invoker.h>
#include <Alert.h>
#include <Bitmap.h>
#include <NodeMonitor.h>
#include <Node.h>
#include <Message.h>
#include <Screen.h>
#include <MessageRunner.h>
#include <Window.h>
#include <Application.h>
#include <Catalog.h>
#include "MoeDefs.h"
#include "MoeUtils.h"
#include "MoeSurface.h"
#include "MoeActiveWindowWatcher.h"
#include "MoeForwardFilter.h"
#include "MoeProperty.h"
#include "MoeWindowSlice.h"
#include "MoeAnime.h"
#include "MoeRectTransformer.h"
#include "MoeMascotMenu.h"
#include "MoeBubbleWindow.h"
#include "MoeMascot.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Mascot"

MoeMascot::MoeMascot(const entry_ref &ref, MoeSurface *surface)
  : MoeWindow(ref.name)
  , mEntry(ref)
  , mSize(1.0)
  , mSide(MOE_LEFT_TOP_RIGHT_BOTTOM)
  , mXRate(0.5)
  , mYRate(0.5)
  , mIsXLocked(false)
  , mIsYLocked(false)
  , mTargetFrame(-10000, -10000, -10000, -10000)
  , mPrevTargetFrame(-10000, -10000, -10000, -10000)
  , mIsReadyToDrag(false)
  , mIsDragging(false)
  , mClickPending(false)
  , mSeatOnBottom(false)
  , mSlideTimer(NULL)
  , mTrigger(NULL)
  , mWinkTrigger(NULL)
  , mBackgroundCheck(NULL)
{
  this->AttachSurface(surface);
  this->PlaceLight();
  this->InitAttr();
  BLooper *activater = this->SliceAt(0)->Looper();
  activater->Lock();
  activater->AddCommonFilter(new MoeForwardFilter(B_WORKSPACE_ACTIVATED, this));
  activater->Unlock();

  this->Run();

  // What is behind the mascot can change while she sits still (the
  // window under her loses focus to the chat bubble, scrolls, ...)
  if (! MoeUtils::IsCompositedDesktop())
    {
      BMessage check(MOE_CHECK_BACKGROUND);
      mBackgroundCheck = new BMessageRunner(BMessenger(this), &check,
					    1000000);
    }

  MoeActiveWindowWatcher::Watcher()->AddObserver(this);
  this->StartNodeMonitoring();
}


MoeMascot::~MoeMascot(void)
{
  this->EndNodeMonitoring();
  MoeActiveWindowWatcher::Watcher()->RemoveObserver(this);
  delete mBackgroundCheck;
  delete mSlideTimer;
  delete mTrigger;
  delete mWinkTrigger;
}


void
MoeMascot::StartNodeMonitoring(void)
{
  BEntry entry(&mEntry);
  
  if (entry.InitCheck() == B_OK)
    {
      node_ref ref;
      entry.GetNodeRef(&ref);
      ::watch_node(&ref, B_ENTRY_MOVED, this);
    }
}


void
MoeMascot::EndNodeMonitoring(void)
{
  ::stop_watching(this);
}


void
MoeMascot::PursuitNode(const BMessage *msg)
{
  ino_t dir;
  dev_t dev;
  const char *name;
  
  msg->FindInt64("to directory", &dir);
  msg->FindInt32("device", &dev);
  msg->FindString("name", &name);
  
  mEntry = entry_ref(dev, dir, name);
}


void
MoeMascot::InitAttr(void)
{
  BNode node;
  attr_info info;

  if (node.SetTo(&mEntry) != B_OK ||
      node.Lock() != B_OK)
    return;

  if (node.GetAttrInfo(MOE_ATTR_SIZE, &info) == B_OK &&
      info.type == B_FLOAT_TYPE &&
      info.size == sizeof(float))
    node.ReadAttr(MOE_ATTR_SIZE, B_FLOAT_TYPE, 0, &mSize, sizeof(float));

  if (node.GetAttrInfo(MOE_ATTR_SIDE, &info) == B_OK &&
      info.type == B_INT32_TYPE &&
      info.size == sizeof(int32))
    node.ReadAttr(MOE_ATTR_SIDE, B_INT32_TYPE, 0, &mSide, sizeof(int32));

  if (node.GetAttrInfo(MOE_ATTR_X_RATE, &info) == B_OK &&
      info.type == B_FLOAT_TYPE &&
      info.size == sizeof(float))
    node.ReadAttr(MOE_ATTR_X_RATE, B_FLOAT_TYPE, 0, &mXRate, sizeof(float));

  // Without a stored Y_RATE (one is saved when she is dragged), sit her
  // on the edge at her lap, found in the picture
  if (node.GetAttrInfo(MOE_ATTR_Y_RATE, &info) == B_OK &&
      info.type == B_FLOAT_TYPE &&
      info.size == sizeof(float))
    node.ReadAttr(MOE_ATTR_Y_RATE, B_FLOAT_TYPE, 0, &mYRate, sizeof(float));
  else
    {
      float seated = SeatedYRate(this->Surface()->Bitmap(),
				 this->Surface()->Bounds());
      if (seated > 0)
	mYRate = seated;
    }

  if (node.GetAttrInfo(MOE_ATTR_X_LOCKED, &info) == B_OK &&
      info.type == B_BOOL_TYPE &&
      info.size == sizeof(bool))
    node.ReadAttr(MOE_ATTR_X_LOCKED, B_BOOL_TYPE, 0, &mIsXLocked, sizeof(bool));

  if (node.GetAttrInfo(MOE_ATTR_Y_LOCKED, &info) == B_OK &&
      info.type == B_BOOL_TYPE &&
      info.size == sizeof(bool))
    node.ReadAttr(MOE_ATTR_Y_LOCKED, B_BOOL_TYPE, 0, &mIsYLocked, sizeof(bool));

  if (node.GetAttrInfo(MOE_ATTR_PREF_APP, &info) == B_OK &&
      info.type == B_STRING_TYPE)
    {
      char *buf = new char [info.size];
      node.ReadAttr(MOE_ATTR_PREF_APP, B_STRING_TYPE, 0,
		    buf, info.size);
      mPrefApp = buf;
      delete[] buf;
    }

  if (node.GetAttrInfo(MOE_ATTR_PREF_WIN, &info) == B_OK &&
      info.type == B_STRING_TYPE)
    {
      char *buf = new char [info.size];
      node.ReadAttr(MOE_ATTR_PREF_WIN, B_STRING_TYPE, 0,
		    buf, info.size);
      mPrefWin = buf;
      delete[] buf;
    }

  node.Unlock();
}


void 
MoeMascot::WriteAttr(const char *name, type_code type,
		     const void *buffer, size_t length)
{
  BNode node;

  if (node.SetTo(&mEntry) != B_OK ||
      node.Lock() != B_OK)
    return;

  node.WriteAttr(name, type, 0, buffer, length);

  node.Unlock();
}


float
MoeMascot::Size(void) const
{
  return mSize;
}


int32
MoeMascot::Side(void) const
{
  return mSide;
}


bool
MoeMascot::IsXLocked(void) const
{
  return mIsXLocked;
}


bool
MoeMascot::IsYLocked(void) const
{
  return mIsYLocked;
}


const BString &
MoeMascot::PrefApp(void) const
{
  return mPrefApp;
}


const BString &
MoeMascot::PrefWin(void) const
{
  return mPrefWin;
}


void
MoeMascot::SetSize(float data)
{
  if (mSize == data)
    return;

  mSize = data;

  this->WriteAttr(MOE_ATTR_SIZE, B_FLOAT_TYPE, &data, sizeof(float));

  BMessage msg(MOE_MASCOT_REOPEN_REQUESTED);
  msg.AddPointer("data", this);
  be_app->PostMessage(&msg);
}


void
MoeMascot::SetSide(int32 data)
{
  if (mSide == data)
    return;

  mSide = data;

  this->WriteAttr(MOE_ATTR_SIDE, B_INT32_TYPE, &data, sizeof(int32));

  this->MoveToPrefered();
}


void
MoeMascot::SetXLock(bool data)
{
  if (mIsXLocked == data)
    return;

  mIsXLocked = data;

  this->WriteAttr(MOE_ATTR_X_LOCKED, B_BOOL_TYPE, &data, sizeof(bool));
}


void
MoeMascot::SetYLock(bool data)
{
  if (mIsYLocked == data)
    return;

  mIsYLocked = data;

  this->WriteAttr(MOE_ATTR_Y_LOCKED, B_BOOL_TYPE, &data, sizeof(bool));
}


void
MoeMascot::SetXRate(float data)
{
  if (mXRate == data)
    return;

  mXRate = data;

  this->WriteAttr(MOE_ATTR_X_RATE, B_FLOAT_TYPE, &data, sizeof(float));
}


void
MoeMascot::SetYRate(float data)
{
  if (mYRate == data)
    return;

  mYRate = data;

  this->WriteAttr(MOE_ATTR_Y_RATE, B_FLOAT_TYPE, &data, sizeof(float));
}


void
MoeMascot::SetPrefApp(const BString &data)
{
  if (mPrefApp == data)
    return;

  mPrefApp = data;

  this->WriteAttr(MOE_ATTR_PREF_APP, B_STRING_TYPE,
		  data.String(), data.Length() + 1);

  this->MoveToPrefered();
}


void
MoeMascot::SetPrefWin(const BString &data)
{
  if (mPrefWin == data)
    return;

  mPrefWin = data;

  this->WriteAttr(MOE_ATTR_PREF_WIN, B_STRING_TYPE,
		  data.String(), data.Length() + 1);

  this->MoveToPrefered();
}


void
MoeMascot::Redraw(void)
{
  if (MoeUtils::IsCompositedDesktop() && ! mIsDragging)
    {
      // Nothing behind her to copy: moving her is enough, her picture
      // does not change (animations redraw themselves)
      delete mTrigger;
      mTrigger = NULL;
      if (this->IsHidden())
	this->Show();
      return;
    }

  if (! this->IsHidden())
    {
      this->Hide();
      this->Sync();
    }

  delete mTrigger;

  if (mIsDragging)
    mTrigger = NULL;
  else
    {
      BMessage msg(MOE_WINDOW_SHOW);
      mTrigger = new BMessageRunner(BMessenger(this),
				    &msg,
				    MoeProperty::Property()->GetRedrawInterval(),
				    1);
    }
}


// A sitting character is wide down to her lap and narrow below it,
// where the legs hang: scanning up from the bottom, the seat is where the
// silhouette gets clearly wider than the legs. Returns the Y_RATE that
// puts that line on the edge she sits on, or 0 if the picture does not
// look like that (standing, or no alpha).
float
MoeMascot::SeatedYRate(const BBitmap *bitmap, BRect bounds)
{
  if (bitmap == NULL || bitmap->ColorSpace() != B_RGBA32)
    return 0;
  int32 w = bounds.IntegerWidth() + 1;
  int32 h = bounds.IntegerHeight() + 1;
  if (h < 16)
    return 0;
  const uint8 *bits = (const uint8 *)bitmap->Bits();
  int32 bpr = bitmap->BytesPerRow();

  int32 *width = new int32[h];
  for (int32 y = 0; y < h; y++)
    {
      int32 left = -1, right = -1;
      const uint8 *row = bits + y * bpr;
      for (int32 x = 0; x < w; x++)
	if (row[x * 4 + 3] > 128)
	  {
	    if (left < 0)
	      left = x;
	    right = x;
	  }
      width[y] = left < 0 ? 0 : right - left + 1;
    }

  // Legs: the typical width of the bottom 15% (skip empty rows)
  int32 bottom = h - 1;
  while (bottom > 0 && width[bottom] == 0)
    bottom--;
  int32 legRows = std::max((int32)3, h * 15 / 100);
  int32 legs = 0, n = 0;
  for (int32 y = bottom; y > bottom - legRows && y >= 0; y--, n++)
    legs = std::max(legs, width[y]);

  // Up from there, the first 3 rows in a row clearly wider than the legs
  float rate = 0;
  int32 run = 0;
  for (int32 y = bottom - legRows; y > h / 3; y--)
    {
      if (width[y] * 10 >= legs * 15)
	{
	  if (++run == 3)
	    {
	      int32 seat = y + 3;    // first row of the legs
	      rate = float(bottom + 1 - seat) / h;
	      break;
	    }
	}
      else
	run = 0;
    }
  delete[] width;

  // A plausible sitting pose hangs between 10% and 60% below the seat
  return (rate >= 0.10 && rate <= 0.60) ? rate : 0;
}


// Where the mascot sits when she is on top of a window (the default
// side): on the tab if she is above it, otherwise on the top edge of the
// window's border. content is the window's content frame, tab its tab
// (not valid if none). Returns the window frame with its border.
static BRect
seat_on_window(BRect content, BRect tab, float centerX, float *seat)
{
  float border = 0;
  bool tabAbove = tab.IsValid() && tab.bottom < content.top
    && content.top - tab.bottom <= 20;
  if (tabAbove)
    border = content.top - tab.bottom;
  BRect outer = content.InsetByCopy(-border, -border);

  *seat = outer.top;
  if (tabAbove && centerX >= tab.left && centerX <= tab.right)
    *seat = tab.top;
  return outer;
}


static bool
is_parked(BRect frame)
{
  return frame.left <= -10000 && frame.top <= -10000;
}


void
MoeMascot::MoveToPrefered(void)
{
  BPoint point;
  BRect frame(this->Frame());
  MoeActiveWindowWatcher *watcher = MoeActiveWindowWatcher::Watcher();
  BString app, win;

  watcher->Lock();
  app = watcher->CurrentApp();
  win = watcher->CurrentWin();
  if (watcher->IsActive() &&
      (mPrefApp.Length() == 0 || mPrefApp == watcher->CurrentApp()) &&
      (mPrefWin.Length() == 0 || mPrefWin == watcher->CurrentWin()))
    {
      mTargetFrame = watcher->CurrentFrame();
      mTargetTab = watcher->CurrentTabFrame();

      // A fullscreen window (a game, a video): its content covers the
      // whole screen, with no tab or border showing. Get out of the way
      // until another window is active, like when there is no window.
      if (mTargetFrame.Contains(BScreen().Frame()))
	{
	  mTargetFrame.Set(-10000, -10000, -10000, -10000);
	  mTargetTab = BRect();
	}
    }
  else
    {
      mTargetFrame.Set(-10000, -10000, -10000, -10000);
      mTargetTab = BRect();
    }
  watcher->Unlock();

  if (mSide == MOE_LEFT_TOP_RIGHT_BOTTOM && ! is_parked(mTargetFrame))
    {
      // Sitting on top of the window: X_RATE moves her along the top
      // edge of the window (border included), Y_RATE is how much of
      // her hangs below what she sits on (the tab or the border).
      float w = frame.Width(), h = frame.Height();
      float seat;
      BRect outer = seat_on_window(mTargetFrame, mTargetTab,
				   mTargetFrame.left + w / 2, &seat);
      float room = outer.Width() - w;
      point.x = room >= 0 ? outer.left + mXRate * room
			  : outer.left + room / 2;   // narrow window: centered
      seat_on_window(mTargetFrame, mTargetTab, point.x + w / 2, &seat);
      point.y = seat - (1 - mYRate) * h;

      // No room above the window (maximized, or at the top of the
      // screen): sit on its bottom edge instead, legs hanging below it,
      // off screen if the window reaches the bottom of the screen.
      BRect screen = BScreen().Frame();
      mSeatOnBottom = point.y < screen.top;
      if (mSeatOnBottom)
	point.y = outer.bottom - (1 - mYRate) * h;

      point.x = std::max(screen.left, std::min(point.x, screen.right - w));
      point.y = std::max(screen.top, point.y);
      if (! mSeatOnBottom)
	point.y = std::min(point.y, screen.bottom - h);
      point.x = floorf(point.x + 0.5f);
      point.y = floorf(point.y + 0.5f);
    }
  else
    {

  MoeRectTransformer frameAccessor(&frame, mSide),
    targetAccessor(&mTargetFrame, mSide);
  MoePointTransformer pointAccessor(&point, mSide);
  pointAccessor.X() = 
    int(targetAccessor.Left() +
	mXRate * std::max(0.0f, targetAccessor.Width() - frameAccessor.Width()));
  pointAccessor.Y() = 
    int(targetAccessor.Top() - 
	targetAccessor.YSign() * ((targetAccessor.YSign() > 0) - mYRate) *
	frameAccessor.Height());
    }

  // Same window resized (or her seat changed): slide there. A window
  // that is only moved keeps her on it without lag, and on another
  // window she jumps. Without a compositor every step would need a new
  // copy of the background, so she jumps too.
  bool sameWindow = app == mLastApp && win == mLastWin
    && ! is_parked(mTargetFrame) && ! is_parked(mLastTarget);
  bool resized = mTargetFrame.Width() != mLastTarget.Width()
    || mTargetFrame.Height() != mLastTarget.Height();
  bool moved = mTargetFrame.LeftTop() != mLastTarget.LeftTop();
  bool slide = sameWindow && (resized || ! moved)
    && MoeUtils::IsCompositedDesktop()
    && ! this->IsHidden() && ! mIsDragging;
  mLastApp = app;
  mLastWin = win;
  mLastTarget = mTargetFrame;

  if (slide && point != frame.LeftTop())
    {
      mSlideTarget = point;
      if (mSlideTimer == NULL)
	{
	  BMessage step(MOE_SLIDE_STEP);
	  mSlideTimer = new BMessageRunner(BMessenger(this), &step, 40000);
	  this->SlideStep();
	}
      return;
    }

  delete mSlideTimer;
  mSlideTimer = NULL;

  if (point != frame.LeftTop() ||
      this->IsHidden())
    {
      this->Redraw();
      this->MoveTo(point);
    }

  this->NotifyBubble();
}


void
MoeMascot::SlideStep(void)
{
  BPoint now = this->Frame().LeftTop();
  BPoint delta = mSlideTarget - now;
  if (fabsf(delta.x) <= 1 && fabsf(delta.y) <= 1)
    {
      delete mSlideTimer;
      mSlideTimer = NULL;
      if (delta != B_ORIGIN)
	this->MoveTo(mSlideTarget);
    }
  else
    {
      // A third of the way each step: fast at first, then easing in
      BPoint step(delta.x / 3, delta.y / 3);
      if (fabsf(step.x) < 1 && delta.x != 0)
	step.x = delta.x > 0 ? 1 : -1;
      if (fabsf(step.y) < 1 && delta.y != 0)
	step.y = delta.y > 0 ? 1 : -1;
      this->MoveTo(BPoint(floorf(now.x + step.x + 0.5f),
			  floorf(now.y + step.y + 0.5f)));
    }
  this->NotifyBubble();
}


void
MoeMascot::NotifyBubble(void)
{
  // The chat bubble follows the mascot
  MoeBubbleWindow* bubble = MoeBubbleWindow::WindowIfExists();
  if (bubble != NULL) {
    BMessage bubbleMsg(MOE_BUBBLE_REPOSITION);
    bubbleMsg.AddRect("mascot_frame", this->Frame());
    bubble->PostMessage(&bubbleMsg);
  }
}


void
MoeMascot::Wink(void)
{
  delete mWinkTrigger;
  mWinkTrigger = NULL;
  MoeAnime *anime = AnimeAt(MoeUtils::Rand(CountAnimes()));
  if (anime != NULL)
    {
      BInvoker *reply = new BInvoker(new BMessage(MOE_WINK_DONE), this);
      anime->Play(reply);
    }
  else
    WinkDone();
}


void
MoeMascot::WinkDone(void)
{
  bigtime_t interval =
  MoeUtils::Rand(MoeProperty::Property()->GetWinkInterval()) + 
    MoeUtils::Rand(MoeProperty::Property()->GetWinkInterval());
  BMessage msg(MOE_WINK);
  mWinkTrigger = new BMessageRunner(BMessenger(this),
				    &msg,
				    interval,
				    1);
}


void
MoeMascot::MouseDown(MoeWindowSlice *slice,
		     BPoint point)
{
  point = slice->ConvertToScreen(point);

  int32 buttons, modifiers;
  slice->Looper()->CurrentMessage()->FindInt32("buttons", &buttons);
  if (buttons & B_SECONDARY_MOUSE_BUTTON)
    {
      slice->Looper()->CurrentMessage()->FindInt32("modifiers", &modifiers);
      bool advanced =
	(modifiers & B_SHIFT_KEY) &&
	(modifiers & B_CONTROL_KEY) &&
	(modifiers & B_COMMAND_KEY);
      MoeMascotMenu *menu = new MoeMascotMenu(this, advanced);
      menu->SetAsyncAutoDestruct(true);
      menu->Go(point, true, true, BRect(-5, -5, 5, 5).OffsetBySelf(point), true);
      return;
    }

  // Check for double-click to open bubble chat
  int32 clicks = 0;
  slice->Looper()->CurrentMessage()->FindInt32("clicks", &clicks);
  if (clicks >= 2) {
    // The first click started listening: it was a double click after all
    mClickPending = false;
    be_app->PostMessage(MOE_VOICE_CANCEL);
    BRect frame = this->Frame();
    BMessage openMsg(MOE_CHAT_BUBBLE_OPEN);
    openMsg.AddRect("mascot_frame", frame);
    be_app->PostMessage(&openMsg);
    return;
  }
  mClickPending = true;

  if (mIsXLocked && mIsYLocked)
    return;

  slice->SetMouseEventMask(B_POINTER_EVENTS);
  mOffset = point - this->Frame().LeftTop();
  mIsReadyToDrag = true;
  mPrevTargetFrame = mTargetFrame;
  mPrevTargetTab = mTargetTab;
}


void
MoeMascot::MouseMoved(MoeWindowSlice *slice,
		      BPoint point, uint32 transit, const BMessage *msg)
{
  if (! mIsReadyToDrag)
    return;

  BPoint offset = slice->ConvertToScreen(point) - this->Frame().LeftTop();
  if (offset == mOffset)
    return;

  BMessage dummy(MOE_DUMMY_MESSAGE);
  slice->DragMessage(&dummy,
		     new BBitmap(this->Surface()->Bitmap()),
		     B_OP_ALPHA,
		     mOffset);

  this->PostMessage(uint32(MOE_WINDOW_REDRAW));

  mIsReadyToDrag = false;
  mIsDragging = true;
}


void
MoeMascot::MouseUp(MoeWindowSlice *slice,
		   BPoint point)
{
  mIsReadyToDrag = false;

  if (! mIsDragging)
    {
      if (mClickPending)
	{
	  // At once: waiting to rule out a double click would make every
	  // question start half a second late
	  BMessage toggle(MOE_VOICE_TOGGLE);
	  toggle.AddRect("mascot_frame", this->Frame());
	  be_app->PostMessage(&toggle);
	}
      mClickPending = false;
      return;
    }
  mClickPending = false;

  mIsDragging = false;

  point = slice->ConvertToScreen(point) - mOffset;

  BRect frame(this->Frame());
  MoeRectTransformer frameAccessor(&frame, mSide),
    targetAccessor(&mPrevTargetFrame, mSide);
  MoePointTransformer pointAccessor(&point, mSide);
  float width, xrate, yrate;

  if (mSide == MOE_LEFT_TOP_RIGHT_BOTTOM && ! is_parked(mPrevTargetFrame))
    {
      // The inverse of MoveToPrefered(), with the same seat
      float w = frame.Width();
      float seat;
      BRect outer = seat_on_window(mPrevTargetFrame, mPrevTargetTab,
				   point.x + w / 2, &seat);
      if (mSeatOnBottom)
	seat = outer.bottom;
      float room = outer.Width() - w;
      xrate = mIsXLocked || room <= 0 ? mXRate
	: std::max(0.0f, std::min(1.0f, (point.x - outer.left) / room));
      // She sits on the window: a drag chooses where along the edge, not
      // how she sits. Storing the height she was dropped at made her
      // stand on the edge (or float) from then on.
      yrate = mYRate;

      BMessage msg(MOE_RATE_MODIFIED);
      msg.AddPoint("data", BPoint(xrate, yrate));
      this->PostMessage(&msg);
      return;
    }

  if (mIsXLocked)
    xrate = mXRate;
  else
    {
      width = targetAccessor.Width() - frameAccessor.Width();
      if (width == 0)
	xrate = 0;
      else
	xrate = (pointAccessor.X() - targetAccessor.Left()) / width;
    }

  if (mIsYLocked)
    yrate = mYRate;
  else
    yrate = (targetAccessor.YSign() > 0) +
      targetAccessor.YSign() * (pointAccessor.Y() - targetAccessor.Top())
      / frameAccessor.Height();

  BMessage msg(MOE_RATE_MODIFIED);
  msg.AddPoint("data", BPoint(xrate, yrate));
  this->PostMessage(&msg);
}


void
MoeMascot::MessageReceived(BMessage *msg)
{
  switch (msg->what)
    {
    default:
      MoeWindow::MessageReceived(msg);
      break;

    case MOE_WINDOW_MODIFIED:
      {
	this->MoveToPrefered();
	break;
      }

    case MOE_RATE_MODIFIED:
      {
	BPoint data;
	msg->FindPoint("data", &data);
	this->SetXRate(data.x);
	this->SetYRate(data.y);
	this->MoveToPrefered();
	break;
      }

    case MOE_WINDOW_REDRAW:
      this->Redraw();
      break;

    case MOE_SLIDE_STEP:
      if (mSlideTimer != NULL)
	this->SlideStep();
      break;

    case MOE_CHECK_BACKGROUND:
      if (! mIsDragging && this->BackgroundChanged())
	this->Redraw();
      break;

    case MOE_WINDOW_SHOW:
      if (this->IsHidden())
	this->Show();
      break;

    case B_WORKSPACE_ACTIVATED:
      this->Redraw();
      break;

    case MOE_SET_SIZE:
      {
	float data;
	msg->FindFloat("data", &data);
	this->SetSize(data);
	break;
      }

    case MOE_SET_SIDE:
      {
	int32 data;
	msg->FindInt32("data", &data);
	this->SetSide(data);
	break;
      }

    case MOE_LOCK_X:
      {
	bool data;
	msg->FindBool("data", &data);
	this->SetXLock(data);
	break;
      }

    case MOE_LOCK_Y:
      {
	bool data;
	msg->FindBool("data", &data);
	this->SetYLock(data);
	break;
      }

    case MOE_SET_PREF_APP_REQUESTED:
      {
	const char *label;

	msg->FindString("label", &label);

	BMessage *execMsg = new BMessage(*msg);
	execMsg->what = MOE_SET_PREF_APP;

	BInvoker *invoker = new BInvoker(execMsg, this);

	BAlert *alert = new BAlert(B_TRANSLATE("Set preferred app"),
				   label,
				   B_TRANSLATE("OK"),
				   B_TRANSLATE("Cancel"),
				   NULL,
				   B_WIDTH_AS_USUAL,
				   B_WARNING_ALERT);
	alert->SetFlags(alert->Flags() | B_AVOID_FOCUS);

	alert->Go(invoker);

	break;
      }

    case MOE_SET_PREF_APP:
      {
	BString data;
	int32 which;

	msg->FindInt32("which", &which);
	if (which != 0)
	  break;

	msg->FindString("data", &data);
	this->SetPrefApp(data);
	break;
      }

    case MOE_SET_PREF_APP_WIN_REQUESTED:
      {
	const char *label;

	msg->FindString("label", &label);

	BMessage *execMsg = new BMessage(*msg);
	execMsg->what = MOE_SET_PREF_APP_WIN;

	BInvoker *invoker = new BInvoker(execMsg, this);

	BAlert *alert = new BAlert(B_TRANSLATE("Set preferred window"),
				   label,
				   B_TRANSLATE("OK"),
				   B_TRANSLATE("Cancel"),
				   NULL,
				   B_WIDTH_AS_USUAL,
				   B_WARNING_ALERT);
	alert->SetFlags(alert->Flags() | B_AVOID_FOCUS);

	alert->Go(invoker);

	break;
      }

    case MOE_SET_PREF_APP_WIN:
      {
	BString data;
	int32 which;

	msg->FindInt32("which", &which);
	if (which != 0)
	  break;

	msg->FindString("data", 0, &data);
	this->SetPrefApp(data);
	msg->FindString("data", 1, &data);
	this->SetPrefWin(data);
	break;
      }

    case MOE_WINK:
      this->Wink();
      break;

    case MOE_WINK_DONE:
      this->WinkDone();
      break;

    case B_NODE_MONITOR:
      this->PursuitNode(msg);
      break;
    }
}


// The listening light: on the front of the hair band of the mascot that
// comes with Moe; on another, on top of the head, a little below the
// top of the picture's opaque part
void
MoeMascot::PlaceLight(void)
{
  if (strcmp(mEntry.name, "moe.png") == 0)
    {
      this->SetLightSpot(46.5 / 98, 23.5 / 168);
      return;
    }
  const BBitmap *bitmap = this->Surface()->Bitmap();
  BRect bounds = this->Surface()->Bounds();
  if (bitmap == NULL || bitmap->ColorSpace() != B_RGBA32)
    return;
  int32 w = bounds.IntegerWidth() + 1;
  int32 h = bounds.IntegerHeight() + 1;
  const uint8 *bits = (const uint8 *)bitmap->Bits();
  int32 bpr = bitmap->BytesPerRow();
  int32 top = -1;
  for (int32 y = 0; y < h && top < 0; y++)
    for (int32 x = 0; x < w; x++)
      if (bits[y * bpr + x * 4 + 3] > 128)
	{
	  top = y;
	  break;
	}
  if (top < 0)
    return;
  int32 y = std::min(h - 1, top + h / 12);
  int32 left = -1, right = -1;
  for (int32 x = 0; x < w; x++)
    if (bits[y * bpr + x * 4 + 3] > 128)
      {
	if (left < 0)
	  left = x;
	right = x;
      }
  if (left < 0)
    return;
  this->SetLightSpot((left + right + 1) / 2.0f / w, (y + 0.5f) / h);
}
