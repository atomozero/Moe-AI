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


#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <String.h>
#include <Message.h>
#include <Bitmap.h>
#include <Screen.h>
#include <Window.h>
#include <OS.h>
#include <MessageRunner.h>
#include <cmath>
#include "MoeDefs.h"
#include "MoeDebugLog.h"
#include "MoeSurface.h"
#include "MoeAnime.h"
#include "MoeWindowSlice.h"
#include "MoeUtils.h"
#include "MoeWindow.h"


#define MOE_INVALIDATE 'Mivd'


bool sIsDebugFrameVisible = false;


void
MoeWindow::SetDebugFrameVisible(bool visible)
{
  if (visible == sIsDebugFrameVisible)
    return;

  sIsDebugFrameVisible = visible;

  thread_info info;
  int32 cookie = 0;

  while (::get_next_thread_info(0, &cookie, &info) == B_OK)
    {
      MoeWindow *win =
	dynamic_cast<MoeWindow*>(BLooper::LooperForThread(info.thread));
      if (win)
	win->PostMessage(MOE_INVALIDATE);
    }
}


bool
MoeWindow::IsDebugFrameVisible(void)
{
  return sIsDebugFrameVisible;
}


MoeWindow::MoeWindow(const char *name)
  : BLooper(name)
  , mSurface(NULL)
  , mBackground(NULL)
  , mBitmap(NULL)
  , mPoint(-10000, -10000)
  , mRing(NULL)
  , mShowCount(-1)
  , mLightX(-1)
  , mLightY(-1)
  , mLightOn(false)
  , mLightPhase(0)
  , mLightTimer(NULL)
{
}


MoeWindow::~MoeWindow(void)
{
  delete mLightTimer;
  delete mBackground;
  delete mRing;
  delete mBitmap;
  delete mSurface;
}


void
MoeWindow::Quit(void)
{
  int32 i;

  for (i = 0; i < this->CountSlices(); i++)
    {
      this->SliceAt(i)->Looper()->Lock();
      this->SliceAt(i)->Looper()->Quit();
    }

  BLooper::Quit();
}


void
MoeWindow::AllocSlices(void)
{
  int32 i, objSize, curSize;

  // The slices cut the mascot's shape out of rectangular windows. With a
  // compositor a transparent window does that by itself: one window is
  // enough, and moves in one piece.
  bool single = MoeUtils::IsCompositedDesktop();
  objSize = single ? 1 : mSurface->CountRects();
  curSize = mSlices.CountItems();

  for (i = curSize; i < objSize; i++)
    {
      BString buf;
      buf << this->Name() << " [" << i << "]";
      MoeWindowSlice *slice = new MoeWindowSlice(this, buf.String());
      mSlices.AddItem(slice);
    }
    
  for (i = objSize; i < curSize; i++)
    {
      this->SliceAt(i)->Looper()->Lock();
      this->SliceAt(i)->Looper()->Quit();
    }

  if (objSize < curSize)
    mSlices.RemoveItems(objSize, curSize - objSize);

  for (i = 0; i < objSize; i++)
    this->SliceAt(i)->SetFrame(single ? mSurface->RegionFrame()
			       : mSurface->RectAt(i));
}


void
MoeWindow::SetCellSize(int32 cellSize)
{
  mSurface->SetCellSize(cellSize);

  this->AllocSlices();
}


void
MoeWindow::AttachSurface(MoeSurface *surface)
{
  delete mBitmap;
  delete mSurface;

  mSurface = surface;

  // With a transparent window the alpha goes to the screen as it is
  mBitmap = new BBitmap(mSurface->Bitmap()->Bounds(),
			MoeUtils::IsCompositedDesktop() ? B_RGBA32 : B_RGB32,
			true);
  mOffscreenView = new BView(mSurface->Bounds(), "", 0, B_WILL_DRAW);
  mBitmap->Lock();
  mBitmap->AddChild(mOffscreenView);
  mBitmap->Unlock();

  this->AllocSlices();
}


int32
MoeWindow::CountSlices(void) const
{
  return mSlices.CountItems();
}


MoeWindowSlice *
MoeWindow::SliceAt(int32 index)
{
  return reinterpret_cast<MoeWindowSlice*>(mSlices.ItemAt(index));
}


MoeSurface *
MoeWindow::Surface(void)
{
  return mSurface;
}


BRect
MoeWindow::Frame(void) const
{
  return mBitmap->Bounds().OffsetToCopy(mPoint);
}


const BBitmap *
MoeWindow::Bitmap(void) const
{
  return mBitmap;
}


status_t
MoeWindow::LockBitmap(void)
{
  return mBitmap->Lock();
}


void
MoeWindow::UnlockBitmap(void)
{
  mBitmap->Unlock();
}


void
MoeWindow::Sync(void)
{
  int32 i;

  for (i = 0; i < this->CountSlices(); i++)
    this->SliceAt(i)->Window()->Sync();
}


void
MoeWindow::ComposeBitmap(bool captureScreen)
{
  BRect bounds;
  int32 i;

  if (MoeUtils::IsCompositedDesktop())
    {
      // The compositor shows what is behind: just the mascot, with its
      // alpha, drawn with B_OP_COPY so that the alpha is kept.
      mClipping = mSurface->Bounds().OffsetToSelf(mPoint) & BScreen().Frame();
      mBitmap->Lock();
      mOffscreenView->SetDrawingMode(B_OP_COPY);
      mOffscreenView->DrawBitmap(mSurface->Bitmap());
      for (int32 j = 1; j < this->CountHandlers(); j++)
	{
	  MoeAnime *anime = dynamic_cast<MoeAnime*>(this->HandlerAt(j));
	  if (anime)
	    anime->Draw(mOffscreenView);
	}
      this->DrawLight(mOffscreenView);
      mOffscreenView->Sync();
      mBitmap->Unlock();
      return;
    }

  if (captureScreen)
    {
      delete mBackground;
      mBackground = NULL;

      bounds = mSurface->Bounds().OffsetToSelf(mPoint);
      mClipping = bounds & BScreen().Frame();
      
      if (! mClipping.IsValid())
	return;

      mBackground = CaptureSettled(mClipping);

      // Remember the 1 px frame around the window, see BackgroundChanged()
      delete mRing;
      mRing = NULL;
      mRingRect = bounds.InsetByCopy(-1, -1) & BScreen().Frame();
      if (mRingRect.IsValid())
	BScreen().GetBitmap(&mRing, false, &mRingRect);
    }

  if (! mClipping.IsValid() || mBackground == NULL)
    return;

  mBitmap->Lock();
  mOffscreenView->SetDrawingMode(B_OP_COPY);
  mOffscreenView->DrawBitmap(mSurface->Bitmap());

  for (i = 1; i < this->CountHandlers(); i++)
    {
      MoeAnime *anime = dynamic_cast<MoeAnime*>(this->HandlerAt(i));
      if (! anime)
	continue;
      anime->Draw(mOffscreenView);
    }
  this->DrawLight(mOffscreenView);

  BBitmap buf(mBitmap);

  mOffscreenView->DrawBitmap(mBackground,
			     mClipping.LeftTop() - mPoint);
  mOffscreenView->SetDrawingMode(B_OP_ALPHA);
  mOffscreenView->DrawBitmap(&buf);
  mBitmap->Unlock();
}


static bool
SameBits(const BBitmap *a, const BBitmap *b)
{
  return a->BitsLength() == b->BitsLength()
    && memcmp(a->Bits(), b->Bits(), a->BitsLength()) == 0;
}


// Copies the screen under a window that was just hidden. The windows
// below repaint asynchronously (on a slow machine that takes well over
// the redraw interval), so wait until two copies in a row are the same.
// Without this the copy may show half-drawn windows (missing text,
// blank panels) around the mascot.
BBitmap *
MoeWindow::CaptureSettled(BRect rect)
{
  const bigtime_t kStep = 50000;
  const int32 kMaxTries = 8;      // at most about half a second

  snooze(kStep);
  BBitmap *prev = NULL;
  for (int32 i = 0; i < kMaxTries; i++)
    {
      BBitmap *cur = NULL;
      if (BScreen().GetBitmap(&cur, false, &rect) != B_OK || cur == NULL)
	{
	  delete cur;
	  return prev;
	}
      if (prev != NULL && SameBits(prev, cur))
	{
	  delete prev;
	  return cur;
	}
      delete prev;
      prev = cur;
      snooze(kStep);
    }
  return prev;
}


bool
MoeWindow::BackgroundChanged(void)
{
  if (mRing == NULL || this->IsHidden())
    return false;
  if (mRingRect != (mSurface->Bounds().OffsetToSelf(mPoint)
		    .InsetByCopy(-1, -1) & BScreen().Frame()))
    return false;	// moved: a redraw is on its way anyway

  BBitmap *now = NULL;
  if (BScreen().GetBitmap(&now, false, &mRingRect) != B_OK || now == NULL)
    {
      delete now;
      return false;
    }

  // Compare only the outermost pixels; inside is the mascot itself
  int32 changed = 0, total = 0;
  if (now->BitsLength() == mRing->BitsLength()
      && (now->ColorSpace() == B_RGB32 || now->ColorSpace() == B_RGBA32))
    {
      int32 w = mRingRect.IntegerWidth() + 1;
      int32 h = mRingRect.IntegerHeight() + 1;
      int32 bpr = now->BytesPerRow();
      const uint8 *a = (const uint8 *)mRing->Bits();
      const uint8 *b = (const uint8 *)now->Bits();
      for (int32 y = 0; y < h; y++)
	{
	  bool edgeRow = (y == 0 || y == h - 1);
	  for (int32 x = 0; x < w; x += edgeRow ? 1 : w - 1)
	    {
	      const uint8 *p = a + y * bpr + x * 4;
	      const uint8 *q = b + y * bpr + x * 4;
	      int32 d = abs(p[0] - q[0]) + abs(p[1] - q[1]) + abs(p[2] - q[2]);
	      total++;
	      if (d > 30)
		changed++;
	      if (w == 1)
		break;
	    }
	}
    }
  delete now;

  // A few pixels (a clock, a blinking cursor) are not worth a redraw
  return changed >= 12 && changed * 100 >= total * 8;
}


void
MoeWindow::Invalidate(BRect updateRect)
{
  int32 i;

  BMessage msg(MOE_INVALIDATE);
  msg.AddRect("frame", updateRect);

  for (i = 0; i < this->CountSlices(); i++)
    {
      MoeWindowSlice *slice = this->SliceAt(i);
      if (slice->mSrcRect.Intersects(updateRect))
	slice->Looper()->PostMessage(&msg, slice);
    }
}


void
MoeWindow::MoveTo(BPoint point)
{
  mPoint = point;

  for (int32 i = 0; i < this->CountSlices(); i++)
    this->SliceAt(i)->MoveTo(mPoint);
}


void
MoeWindow::MoveTo(float x, float y)
{
  this->MoveTo(BPoint(x, y));
}


bool
MoeWindow::IsHidden(void) const
{
  return (mShowCount < 0);
}


void
MoeWindow::Show(void)
{
  if (++mShowCount != 0)
    return;

  this->ComposeBitmap();

  for (int32 i = 0; i < this->CountSlices(); i++)
    this->SliceAt(i)->Window()->Show();
}


void
MoeWindow::Hide(void)
{
  if (--mShowCount != -1)
    return;

  for (int32 i = 0; i < this->CountSlices(); i++)
    this->SliceAt(i)->Window()->Hide();
}


void
MoeWindow::AddAnime(MoeAnime *anime)
{
  this->AddHandler(anime);
}


int32
MoeWindow::CountAnimes(void)
{
  return this->CountHandlers() - 1;
}


MoeAnime *
MoeWindow::AnimeAt(int32 index)
{
  return dynamic_cast<MoeAnime*>(this->HandlerAt(index + 1));
}


void
MoeWindow::FindAnimesMatch(BList *result, const char *prefixMatch)
{
  int32 i;
  size_t matchLength;

  result->MakeEmpty();
  matchLength = ::strlen(prefixMatch);

  for (i = 0; i < this->CountAnimes(); i++)
    {
      MoeAnime *anime = this->AnimeAt(i);
      if (::strncmp(prefixMatch, anime->Name(), matchLength) == 0)
	result->AddItem(anime);
    }
}


void
MoeWindow::MouseDown(MoeWindowSlice *slice,
		     BPoint point)
{
}


void
MoeWindow::MouseUp(MoeWindowSlice *slice,
		   BPoint point)
{
}


void
MoeWindow::MouseMoved(MoeWindowSlice *slice, 
		      BPoint point, uint32 transit, const BMessage *msg)
{
}


void
MoeWindow::MessageReceived(BMessage *msg)
{
  switch (msg->what)
    {
    default:
      BLooper::MessageReceived(msg);
      break;

    case MOE_INVALIDATE:
      {
	BRect frame;
	if (msg->FindRect("frame", &frame) != B_OK)
	  frame = this->Frame().OffsetToSelf(0, 0);
	this->Invalidate(frame);
	break;
      }

    case MOE_LISTEN_LIGHT:
      this->SetListening(msg->GetBool("on", false));
      break;

    case MOE_LIGHT_TICK:
      if (mLightOn)
	{
	  mLightPhase++;
	  this->ComposeBitmap(false);
	  this->Invalidate(this->LightRect());
	}
      break;
    }
}




void
MoeWindow::SetLightSpot(float x, float y)
{
  mLightX = x;
  mLightY = y;
}


void
MoeWindow::SetListening(bool on)
{
  moe_log("light", "%s (spot %.2f, %.2f)", on ? "on" : "off", mLightX,
	  mLightY);
  if (on == mLightOn || mLightX < 0 || mSurface == NULL)
    return;
  mLightOn = on;
  delete mLightTimer;
  mLightTimer = NULL;
  if (on)
    {
      mLightPhase = 0;
      BMessage tick(MOE_LIGHT_TICK);
      mLightTimer = new BMessageRunner(BMessenger(this), &tick, 80000);
    }
  this->ComposeBitmap(false);
  this->Invalidate(this->LightRect());
}


// The light and its glow, in the picture's coordinates
BRect
MoeWindow::LightRect(void)
{
  BRect bounds = mSurface->Bounds();
  float width = bounds.Width() + 1;
  float radius = std::max(3.0f, width * 0.046f);
  BPoint center(bounds.left + mLightX * width,
		bounds.top + mLightY * (bounds.Height() + 1));
  return BRect(center.x - radius * 2 - 2, center.y - radius * 2 - 2,
	       center.x + radius * 2 + 2, center.y + radius * 2 + 2);
}


// A small light on her hair band that pulses about once a second while
// she listens: a cyan glow and a bright centre, blended over the picture
void
MoeWindow::DrawLight(BView *view)
{
  if (! mLightOn || mLightX < 0 || mSurface == NULL)
    return;
  BRect bounds = mSurface->Bounds();
  float width = bounds.Width() + 1;
  float radius = std::max(3.0f, width * 0.046f);
  BPoint center(bounds.left + mLightX * width,
		bounds.top + mLightY * (bounds.Height() + 1));
  float pulse = (sinf(mLightPhase * 2 * M_PI / 12) + 1) / 2;

  view->PushState();
  view->SetDrawingMode(B_OP_ALPHA);
  view->SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_COMPOSITE);
  // The glow grows and fades; the light itself stays bright, so that
  // it is seen at a glance
  view->SetHighColor(0, 200, 255, (uint8)(90 + 130 * pulse));
  view->FillEllipse(center, radius * (1.4f + 0.6f * pulse),
		    radius * (1.4f + 0.6f * pulse));
  view->SetHighColor(40, 215, 255, 255);
  view->FillEllipse(center, radius, radius);
  view->SetHighColor(225, 250, 255, 255);
  view->FillEllipse(center, radius * 0.5f, radius * 0.5f);
  view->PopState();
}
