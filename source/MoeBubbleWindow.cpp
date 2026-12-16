// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Speech Bubble Chat Window
//


#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <Application.h>
#include <Bitmap.h>
#include <Deskbar.h>
#include <MenuItem.h>
#include <PopUpMenu.h>
#include <Directory.h>
#include <File.h>
#include <Button.h>
#include <Font.h>
#include <GroupLayout.h>
#include <LayoutBuilder.h>
#include <Message.h>
#include <MessageQueue.h>
#include <MessageRunner.h>
#include <Region.h>
#include <Screen.h>
#include <ScrollView.h>
#include <Shape.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>
#include <View.h>
#include <Catalog.h>
#include "MoeDefs.h"
#include "MoeBubbleWindow.h"
#include "MoeClaudeClient.h"
#include "MoeActiveWindowWatcher.h"
#include "MoePointerMarker.h"
#include "MoeUtils.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "BubbleWindow"


static MoeBubbleWindow* sBubbleWindow = NULL;

static const uint32 kMsgAutoHide = 'MaHd';
static const uint32 kMsgFollowMascot = 'MbFm';

static const float kDefaultBodyWidth = 300;
static const float kDefaultBodyHeight = 220;
static const float kMinBodyWidth = 200;
static const float kMinBodyHeight = 140;
static const float kTailHeight = 16;
static const float kTailHalfBase = 12;
static const float kShadow = 2;
static const float kCornerRadius = 10;
static const float kPadding = 10;
static const float kGap = 2;          // between mascot and tail tip
static const float kScreenMargin = 4;
static const float kGripSize = 12;
static const int32 kDefaultAutoHideSeconds = 60;


// Draws the bubble over a copy of what is behind the window, so the
// rounded corners and the tail look transparent (Haiku windows have no
// alpha channel). Also handles dragging, the resize grip and the
// context menu, for clicks that land outside the child views.
class BubbleView : public BView
{
public:
  BubbleView(MoeBubbleWindow* owner)
    : BView("bubble_bg", B_WILL_DRAW | B_FRAME_EVENTS),
      fOwner(owner),
      fSide(MOE_TAIL_BOTTOM),
      fTailPos(kDefaultBodyWidth / 2),
      fBackground(NULL),
      fShape(NULL),
      fShapeSide(MOE_TAIL_NONE),
      fShapeTail(0),
      fShapeHasTail(false),
      fMode(kIdle)
  {
    SetViewColor(B_TRANSPARENT_COLOR);
  }

  virtual ~BubbleView(void)
  {
    delete fBackground;
    delete fShape;
  }

  moe_tail_side Side(void) const { return fSide; }
  float TailPos(void) const { return fTailPos; }

  void SetGeometry(moe_tail_side side, float tailPos)
  {
    fSide = side;
    fTailPos = tailPos;
  }

  // Takes ownership. screenRect: the part of the screen the bitmap is a
  // copy of (the window frame, clipped to the screen).
  void SetBackground(BBitmap* background, BRect screenRect)
  {
    if (background != fBackground)
      delete fBackground;
    fBackground = background;
    fBackgroundRect = screenRect;
  }

  BBitmap* Background(void) const { return fBackground; }
  BRect BackgroundRect(void) const { return fBackgroundRect; }

  BRect BodyRect(void) const
  {
    BRect r = Bounds();
    r.right -= kShadow;
    r.bottom -= kShadow;
    switch (fSide) {
      case MOE_TAIL_BOTTOM: r.bottom -= kTailHeight; break;
      case MOE_TAIL_TOP:    r.top += kTailHeight; break;
      case MOE_TAIL_RIGHT:  r.right -= kTailHeight; break;
      case MOE_TAIL_LEFT:   r.left += kTailHeight; break;
      default: break;
    }
    return r;
  }

  BRect GripRect(void) const
  {
    BRect body = BodyRect();
    return BRect(body.right - kGripSize - 3, body.bottom - kGripSize - 3,
                 body.right - 3, body.bottom - 3);
  }

  virtual void Draw(BRect updateRect)
  {
    BRect bounds = Bounds();

    // On a composited desktop the window is really transparent and the
    // compositor shows what is behind. Elsewhere, draw over a copy of
    // what is behind the window.
    bool clear = MoeUtils::IsCompositedDesktop();
    if (!clear) {
      SetDrawingMode(B_OP_COPY);
      SetHighColor(ui_color(B_PANEL_BACKGROUND_COLOR));
      FillRect(bounds);
      if (fBackground != NULL)
        DrawBitmap(fBackground, fBackgroundRect.LeftTop()
                                - Window()->Frame().LeftTop());
    }

    // The bubble shape is rendered by hand (see _RenderShape): app_server
    // antialiases curves with subpixel colors when that is turned on,
    // which leaves colored fringes on the transparent edges.
    _UpdateShape();
    if (fShape != NULL) {
      if (clear) {
        // B_OP_COPY of a B_RGBA32 bitmap keeps its alpha
        SetDrawingMode(B_OP_COPY);
      } else {
        SetDrawingMode(B_OP_ALPHA);
        SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
      }
      DrawBitmap(fShape, B_ORIGIN);
    }

    rgb_color border = {180, 180, 180, 255};

    // Resize grip: a triangle of 2x2 dots in the bottom-right corner.
    // Pixel-aligned and opaque, so no antialiasing: diagonal lines got
    // colored fringes from subpixel antialiasing.
    SetDrawingMode(B_OP_COPY);
    SetHighColor(border);
    BRect grip = GripRect();
    for (int row = 0; row < 3; row++) {
      for (int col = 0; col <= row; col++) {
        float x = floorf(grip.right) - col * 4 - 1;
        float y = floorf(grip.bottom) - (2 - row) * 4 - 1;
        FillRect(BRect(x, y, x + 1, y + 1));
      }
    }
  }

  virtual void MouseDown(BPoint where)
  {
    int32 buttons = B_PRIMARY_MOUSE_BUTTON;
    if (Window()->CurrentMessage() != NULL)
      Window()->CurrentMessage()->FindInt32("buttons", &buttons);

    if ((buttons & B_SECONDARY_MOUSE_BUTTON) != 0) {
      _ShowContextMenu(ConvertToScreen(where));
      return;
    }

    if (!BodyRect().Contains(where))
      return;

    fGrabScreen = ConvertToScreen(where);
    fStartFrame = Window()->Frame();
    fMode = GripRect().Contains(where) ? kResizing : kDragging;
    SetMouseEventMask(B_POINTER_EVENTS,
                      B_LOCK_WINDOW_FOCUS | B_NO_POINTER_HISTORY);
  }

  virtual void MouseMoved(BPoint where, uint32 transit,
                          const BMessage* dragMessage)
  {
    if (fMode == kIdle) {
      BView::MouseMoved(where, transit, dragMessage);
      return;
    }

    BPoint delta = ConvertToScreen(where) - fGrabScreen;
    if (fMode == kDragging) {
      fOwner->DragTo(fStartFrame.LeftTop() + delta);
    } else {
      BRect screen = BScreen(Window()).Frame();
      float width = fStartFrame.Width() + delta.x;
      float height = fStartFrame.Height() + delta.y;
      float minW = kMinBodyWidth + kShadow;
      float minH = kMinBodyHeight + kShadow;
      if (fSide == MOE_TAIL_LEFT || fSide == MOE_TAIL_RIGHT)
        minW += kTailHeight;
      if (fSide == MOE_TAIL_TOP || fSide == MOE_TAIL_BOTTOM)
        minH += kTailHeight;
      if (width < minW) width = minW;
      if (height < minH) height = minH;
      if (fStartFrame.left + width > screen.right)
        width = screen.right - fStartFrame.left;
      if (fStartFrame.top + height > screen.bottom)
        height = screen.bottom - fStartFrame.top;
      fOwner->ResizeDragTo(width, height);
    }
  }

  virtual void MouseUp(BPoint where)
  {
    int32 mode = fMode;
    fMode = kIdle;
    if (mode == kDragging) {
      // A plain click (no movement) does not pin the bubble
      if (Window()->Frame().LeftTop() != fStartFrame.LeftTop())
        fOwner->DragFinished();
    } else if (mode == kResizing) {
      fOwner->ResizeFinished();
    }
  }

  virtual void FrameResized(float width, float height)
  {
    Invalidate();
  }

  // ---- hand-rendered shape ----

  void _UpdateShape(void)
  {
    BRect bounds = Bounds();
    if (fShape != NULL && fShape->Bounds() == bounds
        && fShapeSide == fSide && fShapeTail == fTailPos)
      return;
    delete fShape;
    fShape = new BBitmap(bounds, B_RGBA32);
    if (fShape->InitCheck() != B_OK) {
      delete fShape;
      fShape = NULL;
      return;
    }
    fShapeSide = fSide;
    fShapeTail = fTailPos;
    _RenderShape();
  }

  // Continuous coordinates: pixel (x, y) covers [x, x+1) x [y, y+1).
  static bool _InRoundRect(float px, float py, float l, float t, float r,
                           float b, float radius)
  {
    if (px < l || px > r || py < t || py > b)
      return false;
    float cx = px < l + radius ? l + radius
             : (px > r - radius ? r - radius : px);
    float cy = py < t + radius ? t + radius
             : (py > b - radius ? b - radius : py);
    float dx = px - cx, dy = py - cy;
    return dx * dx + dy * dy <= radius * radius;
  }

  static bool _InTriangle(float px, float py, const BPoint* p)
  {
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

  bool _InBubble(float px, float py) const
  {
    if (_InRoundRect(px, py, fShapeBody.left, fShapeBody.top,
                     fShapeBody.right, fShapeBody.bottom, kCornerRadius))
      return true;
    return fShapeHasTail && _InTriangle(px, py, fShapeTailPts);
  }

  void _RenderShape(void)
  {
    // Body in continuous coordinates: BRect(0,0,9,9) covers [0,10)
    BRect body = BodyRect();
    fShapeBody.Set(body.left, body.top, body.right + 1, body.bottom + 1);
    BPoint pts[3];
    fShapeHasTail = _TailPoints(body, pts);
    if (fShapeHasTail) {
      // Push the base half a pixel into the body and move the points to
      // continuous coordinates, so that body and tail join seamlessly
      for (int i = 0; i < 3; i++)
        fShapeTailPts[i] = pts[i] + BPoint(0.5, 0.5);
      BPoint in;
      switch (fSide) {
        case MOE_TAIL_BOTTOM: in.Set(0, -1); break;
        case MOE_TAIL_TOP:    in.Set(0, 1); break;
        case MOE_TAIL_RIGHT:  in.Set(-1, 0); break;
        default:              in.Set(1, 0); break;
      }
      fShapeTailPts[0] += in;
      fShapeTailPts[2] += in;
    }

    const int kSub = 4;                 // 4x4 samples per pixel
    const float kShadowAlpha = 40 / 255.0f;
    const float kGrey = 180, kWhite = 255;

    int32 width = fShape->Bounds().IntegerWidth() + 1;
    int32 height = fShape->Bounds().IntegerHeight() + 1;
    int32 bpr = fShape->BytesPerRow();
    uint8* bits = (uint8*)fShape->Bits();

    // Pixels well inside the body are plain white
    BRect solid = fShapeBody.InsetByCopy(kCornerRadius + 2, 3);
    BRect solid2 = fShapeBody.InsetByCopy(3, kCornerRadius + 2);

    for (int32 y = 0; y < height; y++) {
      uint8* row = bits + y * bpr;
      for (int32 x = 0; x < width; x++) {
        uint8* px = row + x * 4;      // B_RGBA32: B, G, R, A
        if (solid.Contains(BPoint(x + 0.5f, y + 0.5f))
            || solid2.Contains(BPoint(x + 0.5f, y + 0.5f))) {
          px[0] = px[1] = px[2] = px[3] = 255;
          continue;
        }

        int fill = 0, inner = 0, shadow = 0;
        for (int sy = 0; sy < kSub; sy++) {
          for (int sx = 0; sx < kSub; sx++) {
            float fx = x + (sx + 0.5f) / kSub;
            float fy = y + (sy + 0.5f) / kSub;
            if (_InBubble(fx, fy)) {
              fill++;
              // Inside by more than the 1 px border?
              if (_InBubble(fx - 1, fy) && _InBubble(fx + 1, fy)
                  && _InBubble(fx, fy - 1) && _InBubble(fx, fy + 1))
                inner++;
            } else if (_InRoundRect(fx - kShadow, fy - kShadow,
                         fShapeBody.left, fShapeBody.top,
                         fShapeBody.right, fShapeBody.bottom,
                         kCornerRadius)) {
              shadow++;
            }
          }
        }

        const float n = kSub * kSub;
        float fillA = fill / n;
        float shadowA = shadow / n * kShadowAlpha;
        float alpha = fillA + shadowA;   // the two do not overlap
        if (alpha <= 0) {
          px[0] = px[1] = px[2] = px[3] = 0;
          continue;
        }
        // Not premultiplied: the color of the covered part only
        float grey = fill > 0
          ? (inner * kWhite + (fill - inner) * kGrey) / fill : 0;
        float c = grey * fillA / alpha;  // shadow is black
        uint8 v = (uint8)(c + 0.5f);
        px[0] = px[1] = px[2] = v;
        px[3] = (uint8)(alpha * 255 + 0.5f);
      }
    }
  }

private:
  enum { kIdle, kDragging, kResizing };

  bool _TailPoints(BRect body, BPoint* pts) const
  {
    float lo, hi, pos = fTailPos;
    switch (fSide) {
      case MOE_TAIL_BOTTOM:
      case MOE_TAIL_TOP:
        lo = body.left + kCornerRadius + 10;
        hi = body.right - kCornerRadius - 10;
        break;
      case MOE_TAIL_LEFT:
      case MOE_TAIL_RIGHT:
        lo = body.top + kCornerRadius + 10;
        hi = body.bottom - kCornerRadius - 10;
        break;
      default:
        return false;
    }
    if (pos < lo) pos = lo;
    if (pos > hi) pos = hi;

    switch (fSide) {
      case MOE_TAIL_BOTTOM:
        pts[0] = BPoint(pos - kTailHalfBase, body.bottom);
        pts[1] = BPoint(pos, body.bottom + kTailHeight);
        pts[2] = BPoint(pos + kTailHalfBase, body.bottom);
        break;
      case MOE_TAIL_TOP:
        pts[0] = BPoint(pos - kTailHalfBase, body.top);
        pts[1] = BPoint(pos, body.top - kTailHeight);
        pts[2] = BPoint(pos + kTailHalfBase, body.top);
        break;
      case MOE_TAIL_RIGHT:
        pts[0] = BPoint(body.right, pos - kTailHalfBase);
        pts[1] = BPoint(body.right + kTailHeight, pos);
        pts[2] = BPoint(body.right, pos + kTailHalfBase);
        break;
      case MOE_TAIL_LEFT:
        pts[0] = BPoint(body.left, pos - kTailHalfBase);
        pts[1] = BPoint(body.left - kTailHeight, pos);
        pts[2] = BPoint(body.left, pos + kTailHalfBase);
        break;
      default:
        return false;
    }
    return true;
  }

  void _ShowContextMenu(BPoint screenWhere)
  {
    BPopUpMenu* menu = new BPopUpMenu("bubble", false, false);
    BMenuItem* follow = new BMenuItem(
      B_TRANSLATE("Follow the mascot"), new BMessage(kMsgFollowMascot));
    follow->SetEnabled(fOwner->IsPinned());
    menu->AddItem(follow);
    menu->AddItem(new BMenuItem(
      B_TRANSLATE("Clear conversation"), new BMessage(MOE_CHAT_CLEAR)));
    menu->SetTargetForItems(Window());
    menu->Go(screenWhere, true, false, true);
  }

  MoeBubbleWindow* fOwner;
  moe_tail_side fSide;
  float       fTailPos;
  BBitmap*    fBackground;
  BBitmap*    fShape;
  moe_tail_side fShapeSide;
  float       fShapeTail;
  BRect       fShapeBody;
  bool        fShapeHasTail;
  BPoint      fShapeTailPts[3];
  BRect       fBackgroundRect;
  int32       fMode;
  BPoint      fGrabScreen;
  BRect       fStartFrame;
};


MoeBubbleWindow*
MoeBubbleWindow::Window(void)
{
  // Called from app thread only (via MOE_CHAT_BUBBLE_OPEN handler)
  if (!sBubbleWindow)
    sBubbleWindow = new MoeBubbleWindow();
  return sBubbleWindow;
}


MoeBubbleWindow*
MoeBubbleWindow::WindowIfExists(void)
{
  return sBubbleWindow;
}


MoeBubbleWindow::MoeBubbleWindow(void)
  : BWindow(BRect(0, 0, kDefaultBodyWidth + kShadow,
                  kDefaultBodyHeight + kTailHeight + kShadow),
            "Moe",
            B_NO_BORDER_WINDOW_LOOK,
            B_FLOATING_ALL_WINDOW_FEEL,
            B_NOT_ZOOMABLE | B_NOT_MINIMIZABLE
            | B_CLOSE_ON_ESCAPE
            | B_WILL_ACCEPT_FIRST_CLICK
            | MoeUtils::TransparentWindowFlag()),
    fBusy(false),
    fAutoHideTimer(NULL),
    fBodyWidth(kDefaultBodyWidth),
    fBodyHeight(kDefaultBodyHeight),
    fPinned(false),
    fUnread(false),
    fHasAvoidPoint(false),
    fAutoHideDelay(kDefaultAutoHideSeconds * 1000000LL)
{
  _LoadGeometry();

  fBubbleView = new BubbleView(this);

  fResponseView = new BTextView("response");
  fResponseView->MakeEditable(false);
  fResponseView->MakeSelectable(true);
  fResponseView->SetStylable(true);
  fResponseView->SetWordWrap(true);
  fResponseView->SetViewColor(255, 255, 255);

  BFont font(be_plain_font);
  font.SetSize(font.Size() - 1);
  fResponseView->SetFontAndColor(&font);

  // Vertical scroll bar, so it is visible when there is more text
  fScrollView = new BScrollView("scroll", fResponseView,
                                B_WILL_DRAW | B_FRAME_EVENTS,
                                false, true);

  fInput = new BTextControl("input", NULL, "",
                            new BMessage(MOE_CHAT_SEND));

  BGroupLayout* bubbleLayout = new BGroupLayout(B_VERTICAL, 4);
  fBubbleView->SetLayout(bubbleLayout);
  BLayoutBuilder::Group<>(bubbleLayout)
    .Add(fScrollView, 10)
    .Add(fInput);
  _SetInsets(MOE_TAIL_BOTTOM);

  BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
    .Add(fBubbleView);
}


MoeBubbleWindow::~MoeBubbleWindow(void)
{
  _StopAutoHideTimer();
  sBubbleWindow = NULL;
}


// ---------- geometry ----------


void
MoeBubbleWindow::_SetInsets(moe_tail_side side)
{
  // Room for rounded corners, the shadow and the tail. The margins are
  // also the drag handle and hold the resize grip.
  float inset = kPadding + kCornerRadius / 2;
  float left = inset, top = inset;
  float right = inset + kShadow, bottom = inset + kShadow;
  switch (side) {
    case MOE_TAIL_BOTTOM: bottom += kTailHeight; break;
    case MOE_TAIL_TOP:    top += kTailHeight; break;
    case MOE_TAIL_RIGHT:  right += kTailHeight; break;
    case MOE_TAIL_LEFT:   left += kTailHeight; break;
    default: break;
  }
  BGroupLayout* layout = (BGroupLayout*)fBubbleView->GetLayout();
  layout->SetInsets(left, top, right, bottom);
}


BRect
MoeBubbleWindow::_UsableScreen(BRect* deskbarFrame) const
{
  BRect screen = BScreen(const_cast<MoeBubbleWindow*>(this)).Frame();
  *deskbarFrame = BDeskbar().Frame();
  return screen.InsetByCopy(kScreenMargin, kScreenMargin);
}


static float
_OverlapArea(BRect a, BRect b)
{
  if (!a.IsValid() || !b.IsValid() || !a.Intersects(b))
    return 0;
  BRect i = a & b;
  return (i.Width() + 1) * (i.Height() + 1);
}


void
MoeBubbleWindow::_ComputePlacement(BRect mascot, BRect* outFrame,
                                   moe_tail_side* outSide,
                                   float* outTailPos) const
{
  // Try the four sides of the mascot. A position is rejected if it does
  // not fit the screen, covers the Deskbar, the mascot or the avoid
  // point; among the others the one that covers the least of the active
  // window wins, ties going to the preference order (above, below,
  // right, left).
  BRect deskbar;
  BRect usable = _UsableScreen(&deskbar);

  BRect active;
  MoeActiveWindowWatcher* watcher = MoeActiveWindowWatcher::Watcher();
  watcher->Lock();
  if (watcher->IsActive())
    active = watcher->CurrentFrame();
  watcher->Unlock();

  BPoint center((mascot.left + mascot.right) / 2,
                (mascot.top + mascot.bottom) / 2);

  static const moe_tail_side kOrder[] = {
    MOE_TAIL_BOTTOM, MOE_TAIL_TOP, MOE_TAIL_LEFT, MOE_TAIL_RIGHT
  };

  bool found = false;
  float bestScore = 0;
  for (int32 i = 0; i < 4; i++) {
    moe_tail_side side = kOrder[i];
    bool vertical = (side == MOE_TAIL_BOTTOM || side == MOE_TAIL_TOP);
    float w = fBodyWidth + kShadow + (vertical ? 0 : kTailHeight);
    float h = fBodyHeight + kShadow + (vertical ? kTailHeight : 0);

    float x, y;
    switch (side) {
      case MOE_TAIL_BOTTOM:   // above the mascot
        x = center.x - fBodyWidth / 2;
        y = mascot.top - kGap - h;
        break;
      case MOE_TAIL_TOP:      // below
        x = center.x - fBodyWidth / 2;
        y = mascot.bottom + kGap;
        break;
      case MOE_TAIL_LEFT:     // right of the mascot
        x = mascot.right + kGap;
        y = center.y - fBodyHeight / 2;
        break;
      default:                // MOE_TAIL_RIGHT: left of the mascot
        x = mascot.left - kGap - w;
        y = center.y - fBodyHeight / 2;
        break;
    }

    // Slide along the side to stay on screen
    if (vertical) {
      if (x < usable.left) x = usable.left;
      if (x + w > usable.right) x = usable.right - w;
    } else {
      if (y < usable.top) y = usable.top;
      if (y + h > usable.bottom) y = usable.bottom - h;
    }

    BRect frame(x, y, x + w, y + h);
    if (!usable.Contains(frame))
      continue;
    if (deskbar.IsValid() && frame.Intersects(deskbar))
      continue;
    if (frame.Intersects(mascot))
      continue;
    if (fHasAvoidPoint
        && frame.InsetByCopy(-16, -16).Contains(fAvoidPoint))
      continue;

    float score = _OverlapArea(frame, active) + i * 1000;
    if (!found || score < bestScore) {
      found = true;
      bestScore = score;
      *outFrame = frame;
      *outSide = side;
      *outTailPos = vertical ? center.x - x : center.y - y;
    }
  }

  if (found)
    return;

  // Nothing fits: above the mascot, pushed fully onto the screen
  float w = fBodyWidth + kShadow;
  float h = fBodyHeight + kShadow + kTailHeight;
  float x = center.x - fBodyWidth / 2;
  float y = mascot.top - kGap - h;
  if (x + w > usable.right) x = usable.right - w;
  if (x < usable.left) x = usable.left;
  if (y + h > usable.bottom) y = usable.bottom - h;
  if (y < usable.top) y = usable.top;
  *outFrame = BRect(x, y, x + w, y + h);
  *outSide = MOE_TAIL_BOTTOM;
  *outTailPos = center.x - x;
}


// Haiku windows have no alpha channel and no shape, so the bubble draws
// a copy of what is behind it. The copy for a new frame is taken from the
// screen *before* the window moves there; where the bubble itself is on
// screen now, the old copy fills in. No need to hide the window, so no
// flicker while it follows the mascot, is dragged or resized.
void
MoeBubbleWindow::_ComposeBackground(BRect newFrame)
{
  if (MoeUtils::IsCompositedDesktop())
    return;  // the compositor shows what is behind

  BRect area = newFrame & BScreen(this).Frame();
  if (!area.IsValid()) {
    fBubbleView->SetBackground(NULL, BRect());
    return;
  }

  BBitmap* shot = NULL;
  if (BScreen(this).GetBitmap(&shot, false, &area) != B_OK || shot == NULL) {
    delete shot;
    return;  // keep the old copy
  }

  BBitmap* old = fBubbleView->Background();
  BRect oldRect = fBubbleView->BackgroundRect();
  if (!IsHidden() && old != NULL) {
    BRect covered = Frame() & oldRect & area;
    if (covered.IsValid()) {
      BBitmap* result = new BBitmap(area.OffsetToCopy(B_ORIGIN), B_RGB32,
                                    true);
      BView* view = new BView(result->Bounds(), "compose", 0, 0);
      result->AddChild(view);
      if (result->InitCheck() == B_OK && result->Lock()) {
        view->DrawBitmap(shot, B_ORIGIN);
        view->DrawBitmap(old,
                         covered.OffsetByCopy(-oldRect.left, -oldRect.top),
                         covered.OffsetByCopy(-area.left, -area.top));
        view->Sync();
        result->Unlock();
        delete shot;
        shot = result;
      } else {
        delete result;
      }
    }
  }
  fBubbleView->SetBackground(shot, area);
}


void
MoeBubbleWindow::_ApplyGeometry(BRect frame, moe_tail_side side,
                                float tailPos, bool forceShow)
{
  bool visible = !IsHidden();
  _ComposeBackground(frame);
  fBubbleView->SetGeometry(side, tailPos);
  _SetInsets(side);
  MoveTo(frame.LeftTop());
  ResizeTo(frame.Width(), frame.Height());
  if (!visible && forceShow)
    Show();
  fBubbleView->Invalidate();
}


void
MoeBubbleWindow::DragTo(BPoint where)
{
  BRect frame = Frame();
  frame.OffsetTo(where);
  _ComposeBackground(frame);
  MoveTo(where);
  fBubbleView->Invalidate();
}


void
MoeBubbleWindow::ResizeDragTo(float width, float height)
{
  BRect frame = Frame();
  frame.right = frame.left + width;
  frame.bottom = frame.top + height;
  _ComposeBackground(frame);
  ResizeTo(width, height);
}


void
MoeBubbleWindow::_PlaceNear(BRect mascotFrame, bool forceShow)
{
  // A hidden mascot is parked far off screen: stay where we are
  if (!forceShow && !mascotFrame.Intersects(BScreen(this).Frame()))
    return;

  BRect frame;
  moe_tail_side side;
  float tailPos;
  _ComputePlacement(mascotFrame, &frame, &side, &tailPos);

  // Nothing to do if the mascot moved but the bubble would not
  if (!forceShow && frame == Frame() && side == fBubbleView->Side()
      && tailPos == fBubbleView->TailPos())
    return;

  _ApplyGeometry(frame, side, tailPos, forceShow);
}


void
MoeBubbleWindow::ShowNear(BRect mascotFrame)
{
  if (!Lock())
    return;

  fLastMascotFrame = mascotFrame;
  if (fPinned) {
    BRect deskbar;
    BRect usable = _UsableScreen(&deskbar);
    BRect frame(fPinnedAt.x, fPinnedAt.y,
                fPinnedAt.x + fBodyWidth + kShadow,
                fPinnedAt.y + fBodyHeight + kShadow);
    // Keep it on screen if the resolution changed since it was pinned
    if (frame.right > usable.right)
      frame.OffsetBy(usable.right - frame.right, 0);
    if (frame.bottom > usable.bottom)
      frame.OffsetBy(0, usable.bottom - frame.bottom);
    if (frame.left < usable.left)
      frame.OffsetBy(usable.left - frame.left, 0);
    if (frame.top < usable.top)
      frame.OffsetBy(0, usable.top - frame.top);
    _ApplyGeometry(frame, MOE_TAIL_NONE, 0, true);
  } else {
    _PlaceNear(mascotFrame, true);
  }

  Activate();
  fInput->MakeFocus(true);
  Unlock();
}


void
MoeBubbleWindow::RepositionNear(BRect mascotFrame)
{
  if (!Lock())
    return;
  fLastMascotFrame = mascotFrame;
  if (!IsHidden() && !fPinned)
    _PlaceNear(mascotFrame, false);
  Unlock();
}


void
MoeBubbleWindow::SetAvoidPoint(BPoint point)
{
  if (!Lock())
    return;
  fAvoidPoint = point;
  fHasAvoidPoint = true;
  if (!IsHidden() && !fPinned && fLastMascotFrame.IsValid())
    _PlaceNear(fLastMascotFrame, false);
  Unlock();
}


void
MoeBubbleWindow::ClearAvoidPoint(void)
{
  if (!Lock())
    return;
  fHasAvoidPoint = false;
  Unlock();
}


void
MoeBubbleWindow::DragFinished(void)
{
  // Moved by hand: stay here, without a tail, until "Follow the mascot"
  BRect body = fBubbleView->BodyRect();
  BRect frame = Frame();
  BRect pinned(frame.left + body.left, frame.top + body.top,
               frame.left + body.right + kShadow,
               frame.top + body.bottom + kShadow);

  fPinned = true;
  fPinnedAt = pinned.LeftTop();
  _ApplyGeometry(pinned, MOE_TAIL_NONE, 0, false);
  _SaveGeometry();
}


void
MoeBubbleWindow::ResizeFinished(void)
{
  BRect body = fBubbleView->BodyRect();
  fBodyWidth = body.Width();
  fBodyHeight = body.Height();
  _SaveGeometry();

  if (fPinned)
    _ApplyGeometry(Frame(), MOE_TAIL_NONE, 0, false);
  else if (fLastMascotFrame.IsValid())
    _PlaceNear(fLastMascotFrame, false);
}


void
MoeBubbleWindow::FollowMascot(void)
{
  fPinned = false;
  _SaveGeometry();
  if (fLastMascotFrame.IsValid())
    _PlaceNear(fLastMascotFrame, false);
}


// Geometry is stored as "width height pinned x y" in bubble_geometry.
void
MoeBubbleWindow::_LoadGeometry(void)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << "bubble_geometry";
  BFile file(path.String(), B_READ_ONLY);
  if (file.InitCheck() == B_OK) {
    char buf[128];
    ssize_t n = file.Read(buf, sizeof(buf) - 1);
    if (n > 0) {
      buf[n] = '\0';
      float w, h, x, y;
      int pinned;
      if (sscanf(buf, "%f %f %d %f %f", &w, &h, &pinned, &x, &y) == 5) {
        BRect screen = BScreen().Frame();
        if (w >= kMinBodyWidth && w <= screen.Width()
            && h >= kMinBodyHeight && h <= screen.Height()) {
          fBodyWidth = w;
          fBodyHeight = h;
        }
        fPinned = pinned != 0;
        fPinnedAt.Set(x, y);
      }
    }
  }

  // Seconds before an unused bubble hides itself; 0 = never
  BString hidePath(MOE_CONFIG_DIRECTORY);
  hidePath << "bubble_autohide";
  BFile hideFile(hidePath.String(), B_READ_ONLY);
  if (hideFile.InitCheck() == B_OK) {
    char buf[16];
    ssize_t n = hideFile.Read(buf, sizeof(buf) - 1);
    if (n > 0) {
      buf[n] = '\0';
      int seconds = atoi(buf);
      if (seconds >= 0 && seconds <= 3600)
        fAutoHideDelay = seconds * 1000000LL;
    }
  }
}


void
MoeBubbleWindow::_SaveGeometry(void)
{
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  BString path(MOE_CONFIG_DIRECTORY);
  path << "bubble_geometry";
  BFile file(path.String(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
  if (file.InitCheck() != B_OK)
    return;
  BString data;
  data.SetToFormat("%.0f %.0f %d %.0f %.0f\n", fBodyWidth, fBodyHeight,
                   fPinned ? 1 : 0, fPinnedAt.x, fPinnedAt.y);
  file.Write(data.String(), data.Length());
}


void
MoeBubbleWindow::_AppendStyled(const char* text, rgb_color color, bool bold)
{
  BFont font(be_plain_font);
  font.SetSize(font.Size() - 1);
  if (bold)
    font.SetFace(B_BOLD_FACE);

  int32 start = fResponseView->TextLength();
  fResponseView->Insert(start, text, strlen(text));
  int32 end = fResponseView->TextLength();
  fResponseView->SetFontAndColor(start, end, &font, B_FONT_ALL, &color);
  _ScrollToBottom();
}


static BString
_ReadConfig(const char* filename, const char* defaultVal)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << filename;
  BFile file(path.String(), B_READ_ONLY);
  if (file.InitCheck() != B_OK)
    return BString(defaultVal);
  off_t size;
  file.GetSize(&size);
  if (size <= 0 || size > 4096)
    return BString(defaultVal);
  BString result;
  char* buf = result.LockBuffer(size + 1);
  file.Read(buf, size);
  buf[size] = '\0';
  result.UnlockBuffer(size);
  result.Trim();
  return result.Length() > 0 ? result : BString(defaultVal);
}


static void
_UpdateTtsConfig(const char* voice, const char* speed)
{
  BString configPath;
  configPath << "/boot/home/config/non-packaged/data/pipertts/models/"
             << voice << "/it_config.txt";

  BFile configFile(configPath.String(), B_READ_ONLY);
  if (configFile.InitCheck() != B_OK)
    return;

  off_t size;
  configFile.GetSize(&size);
  if (size <= 0 || size > 2048)
    return;

  char* buf = new char[size + 1];
  configFile.Read(buf, size);
  buf[size] = '\0';
  BString config(buf);
  delete[] buf;
  configFile.Unset();

  // Replace length_scale line
  BString newConfig;
  int32 pos = 0;
  while (pos < config.Length()) {
    int32 eol = config.FindFirst("\n", pos);
    if (eol < 0) eol = config.Length();

    BString line;
    config.CopyInto(line, pos, eol - pos);

    if (line.FindFirst("\"length_scale\"") >= 0) {
      newConfig << "\"length_scale\"=" << speed << "f\n";
    } else {
      newConfig << line << "\n";
    }
    pos = eol + 1;
  }

  BFile writeFile(configPath.String(), B_WRITE_ONLY | B_ERASE_FILE);
  if (writeFile.InitCheck() == B_OK)
    writeFile.Write(newConfig.String(), newConfig.Length());
}


static BString sLastVoice;
static BString sLastSpeed;

static void
_SpeakText(const char* text, const char* lang)
{
  BString enabled = _ReadConfig("tts_enabled", "0");
  if (enabled != "1")
    return;

  BString voice = _ReadConfig("tts_voice", "espeak");
  BString speed = _ReadConfig("tts_speed", "160");

  // Sanitize voice and speed: whitelist safe characters only
  for (int32 i = voice.Length() - 1; i >= 0; i--) {
    char c = voice[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || (c >= '0' && c <= '9') || c == '-' || c == '_'))
      voice.Remove(i, 1);
  }
  for (int32 i = speed.Length() - 1; i >= 0; i--) {
    char c = speed[i];
    if (!(c >= '0' && c <= '9') && c != '.')
      speed.Remove(i, 1);
  }
  if (voice.Length() == 0) voice = "espeak";
  if (speed.Length() == 0) speed = "160";

  // Kill any ongoing TTS playback
  system("pkill -f moe_tts_speak 2>/dev/null; pkill pipertts 2>/dev/null; pkill espeak 2>/dev/null");

  // Write text to temp file
  BFile tmpFile("/tmp/moe_tts_text.txt",
                B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
  if (tmpFile.InitCheck() == B_OK)
    tmpFile.Write(text, strlen(text));
  tmpFile.Unset();

  BString cmd;

  if (voice == "espeak") {
    // espeak: instant playback
    BString espeakLang(lang && lang[0] ? lang : "it");
    cmd << "espeak -v " << espeakLang
        << " -s " << speed
        << " -p 50"
        << " -f /tmp/moe_tts_text.txt &";
  } else {
    // Piper TTS with instant filler hack:
    // 1. Play a random pre-cached filler WAV instantly
    // 2. Generate real audio in background
    // 3. Play real audio when ready

    // Update piper config if settings changed
    if (voice != sLastVoice || speed != sLastSpeed) {
      float lengthScale = 0.8;
      int speedInt = atoi(speed.String());
      if (speedInt <= 130) lengthScale = 1.0;
      else if (speedInt <= 160) lengthScale = 0.8;
      else if (speedInt <= 190) lengthScale = 0.7;
      else lengthScale = 0.6;
      BString scaleStr;
      scaleStr.SetToFormat("%.1f", lengthScale);
      _UpdateTtsConfig(voice.String(), scaleStr.String());
      sLastVoice = voice;
      sLastSpeed = speed;
    }

    // Split text into sentences
    BString fullText(text);
    int32 tpos = 0;
    int32 sentNum = 0;

    while (tpos < fullText.Length()) {
      int32 end = -1;
      const char* delims[] = { ". ", "! ", "? ", ".\n", "!\n", "?\n" };
      for (int d = 0; d < 6; d++) {
        int32 found = fullText.FindFirst(delims[d], tpos);
        if (found >= 0 && (end < 0 || found < end))
          end = found;
      }
      BString sentence;
      if (end >= 0) {
        fullText.CopyInto(sentence, tpos, end - tpos + 1);
        tpos = end + 2;
      } else {
        fullText.CopyInto(sentence, tpos, fullText.Length() - tpos);
        tpos = fullText.Length();
      }
      sentence.Trim();
      if (sentence.Length() == 0) continue;

      BString tmpPath;
      tmpPath << "/tmp/moe_tts_" << sentNum << ".txt";
      BFile stFile(tmpPath.String(),
                   B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
      if (stFile.InitCheck() == B_OK)
        stFile.Write(sentence.String(), sentence.Length());
      stFile.Unset();
      sentNum++;
    }

    BString piperCmd;
    piperCmd << "pipertts -m " << voice;
    if (lang && lang[0])
      piperCmd << " -l " << lang;

    // Build fully pipelined script:
    // - Start generating sentence 0 WAV immediately in background
    // - Play filler while waiting
    // - Then for each sentence: play it while generating the next
    BString script("#!/bin/sh\n");
    int fillerNum = rand() % 6;

    if (sentNum > 0) {
      // Start generating first sentence immediately (parallel with filler)
      script << piperCmd << " -f /tmp/moe_tts_0.txt"
             << " -o /tmp/moe_tts_0.wav &\n";
      script << "GEN_PID=$!\n";

      // Play filler while sentence 0 generates
      script << "ffplay -nodisp -autoexit "
             << MOE_CONFIG_DIRECTORY << "tts_cache/filler_"
             << fillerNum << ".wav 2>/dev/null\n";

      // Wait for sentence 0 to finish generating
      script << "wait $GEN_PID\n";

      // For each sentence: play current, generate next in parallel
      for (int32 i = 0; i < sentNum; i++) {
        if (i < sentNum - 1) {
          // Start generating next sentence in background
          script << piperCmd << " -f /tmp/moe_tts_" << (i + 1)
                 << ".txt -o /tmp/moe_tts_" << (i + 1) << ".wav &\n";
          script << "GEN_PID=$!\n";
        }
        // Play current sentence
        script << "ffplay -nodisp -autoexit /tmp/moe_tts_"
               << i << ".wav 2>/dev/null\n";
        if (i < sentNum - 1)
          script << "wait $GEN_PID\n";
      }
    }

    // Cleanup temp files after playback
    script << "rm -f /tmp/moe_tts_*.txt /tmp/moe_tts_*.wav "
              "/tmp/moe_tts_speak.sh 2>/dev/null\n";

    BFile scriptFile("/tmp/moe_tts_speak.sh",
                     B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
    if (scriptFile.InitCheck() == B_OK)
      scriptFile.Write(script.String(), script.Length());
    scriptFile.Unset();

    cmd << "chmod +x /tmp/moe_tts_speak.sh && /tmp/moe_tts_speak.sh &";
  }

  system(cmd.String());
}


void
MoeBubbleWindow::SetResponse(const char* text)
{
  // Check for language tag [lang:XX] at start
  BString displayText(text);
  BString lang("it");

  if (displayText.FindFirst("[lang:") == 0) {
    int32 end = displayText.FindFirst("]");
    if (end > 6 && end <= 16) {
      BString rawLang;
      displayText.CopyInto(rawLang, 6, end - 6);
      // Sanitize: only allow a-z, A-Z, 0-9, dash, underscore
      BString safeLang;
      for (int32 i = 0; i < rawLang.Length(); i++) {
        char c = rawLang[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
            || (c >= '0' && c <= '9') || c == '-' || c == '_')
          safeLang << c;
      }
      if (safeLang.Length() >= 2)
        lang = safeLang;
      displayText.Remove(0, end + 1);
      while (displayText.Length() > 0
             && (displayText[0] == ' ' || displayText[0] == '\n'))
        displayText.Remove(0, 1);
    }
  }

  rgb_color moeColor = {0, 100, 60, 255};
  BString msg;
  msg << "Moe: " << displayText << "\n";
  _AppendStyled(msg.String(), moeColor, false);
  if (!IsActive())
    fUnread = true;

  // Speak the response
  _SpeakText(displayText.String(), lang.String());
}


void
MoeBubbleWindow::SetError(const char* text)
{
  rgb_color red = {200, 0, 0, 255};
  BString msg;
  msg << text << "\n";
  _AppendStyled(msg.String(), red, true);
  if (!IsActive())
    fUnread = true;
}


void
MoeBubbleWindow::SetToolProgress(const char* toolName)
{
  rgb_color toolColor = {120, 80, 0, 255};
  BString msg;
  msg << "  \xe2\x9a\x99 " << toolName << "\n";
  _AppendStyled(msg.String(), toolColor, false);
}


void
MoeBubbleWindow::SetBusy(bool busy)
{
  fBusy = busy;
  fInput->SetEnabled(!busy);
  if (busy) {
    _StopAutoHideTimer();
    rgb_color gray = {150, 150, 150, 255};
    _AppendStyled(B_TRANSLATE("Thinking" B_UTF8_ELLIPSIS "\n"), gray, false);
  } else {
    _ResetAutoHideTimer();
  }
}


void
MoeBubbleWindow::MessageReceived(BMessage* msg)
{
  switch (msg->what) {
    case MOE_CHAT_SEND:
    {
      if (fBusy)
        break;

      const char* text = fInput->Text();
      if (text == NULL || text[0] == '\0')
        break;

      BString userText(text);
      fInput->SetText("");

      // A new question: the previous answer's marker is done
      MoePointerMarker::Marker()->HideMarker();
      fHasAvoidPoint = false;

      // Show user message in bubble
      rgb_color userColor = {0, 0, 160, 255};
      BString userMsg;
      userMsg << B_TRANSLATE("You: ") << userText << "\n";
      _AppendStyled(userMsg.String(), userColor, true);

      SetBusy(true);

      MoeClaudeClient::Client()->SendChat(userText.String(),
                                          BMessenger(this));
      break;
    }

    case MOE_CHAT_RESPONSE:
    {
      const char* text;
      if (msg->FindString("text", &text) == B_OK)
        SetResponse(text);
      SetBusy(false);
      break;
    }

    case MOE_CHAT_ERROR:
    {
      const char* error;
      if (msg->FindString("error", &error) == B_OK)
        SetError(error);
      SetBusy(false);
      break;
    }

    case MOE_CHAT_TOOL_PROGRESS:
    {
      const char* toolName;
      if (msg->FindString("tool", &toolName) == B_OK)
        SetToolProgress(toolName);
      break;
    }

    case MOE_CHAT_CLEAR:
    {
      _ClearResponse();
      MoeClaudeClient::Client()->ClearHistory();
      break;
    }

    case MOE_BUBBLE_REPOSITION:
    {
      // While the mascot moves these pile up: only the newest counts
      BMessageQueue* queue = MessageQueue();
      queue->Lock();
      bool newer = queue->FindMessage(MOE_BUBBLE_REPOSITION, 0) != NULL;
      queue->Unlock();
      if (newer)
        break;

      BRect mascotFrame;
      if (msg->FindRect("mascot_frame", &mascotFrame) == B_OK) {
        fLastMascotFrame = mascotFrame;
        if (!IsHidden() && !fPinned)
          _PlaceNear(mascotFrame, false);
      }
      break;
    }

    case kMsgFollowMascot:
      FollowMascot();
      break;

    case kMsgAutoHide:
    {
      _StopAutoHideTimer();  // the one-shot runner has fired
      if (IsHidden())
        break;
      if (_CanAutoHide())
        Hide();
      else if (!fBusy)
        _ResetAutoHideTimer();  // check again later
      break;
    }

    default:
      BWindow::MessageReceived(msg);
      break;
  }
}


void
MoeBubbleWindow::Hide(void)
{
  // The marker belongs to the conversation in the bubble
  MoePointerMarker::Marker()->HideMarker();
  fHasAvoidPoint = false;
  BWindow::Hide();
}


bool
MoeBubbleWindow::QuitRequested(void)
{
  _StopAutoHideTimer();
  Hide();
  return false;
}


void
MoeBubbleWindow::WindowActivated(bool active)
{
  if (active) {
    fUnread = false;
    fInput->MakeFocus(true);
    _StopAutoHideTimer();
  } else if (!fBusy) {
    _ResetAutoHideTimer();
  }
  BWindow::WindowActivated(active);
}


void
MoeBubbleWindow::WorkspaceActivated(int32 workspace, bool active)
{
  if (!active && !IsHidden())
    Hide();
  BWindow::WorkspaceActivated(workspace, active);
}


bool
MoeBubbleWindow::_CanAutoHide(void) const
{
  // Never hide a bubble that is working, holds an answer the user has
  // not looked at yet, has the focus or has the pointer over it.
  if (fBusy || fUnread || IsActive())
    return false;
  BPoint where;
  uint32 buttons;
  get_mouse(&where, &buttons);
  return !Frame().Contains(where);
}


void
MoeBubbleWindow::_ResetAutoHideTimer(void)
{
  _StopAutoHideTimer();
  if (fAutoHideDelay <= 0)
    return;
  BMessage msg(kMsgAutoHide);
  fAutoHideTimer = new BMessageRunner(BMessenger(this),
                                      &msg, fAutoHideDelay, 1);
}


void
MoeBubbleWindow::_StopAutoHideTimer(void)
{
  delete fAutoHideTimer;
  fAutoHideTimer = NULL;
}


void
MoeBubbleWindow::_ClearResponse(void)
{
  fResponseView->SetText("");
}


void
MoeBubbleWindow::_ScrollToBottom(void)
{
  float height = fResponseView->TextHeight(0, fResponseView->CountLines() - 1);
  BRect bounds = fResponseView->Bounds();
  float scrollTo = height - bounds.Height();
  if (scrollTo > 0)
    fResponseView->ScrollTo(0, scrollTo);
}
