// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Speech Bubble Chat Window
//


#ifndef MOE_BUBBLE_WINDOW_H
#define MOE_BUBBLE_WINDOW_H


#include <Window.h>
#include <String.h>
#include <Point.h>
#include <Rect.h>


class BTextView;
class BScrollView;
class BTextControl;
class BButton;
class BMessageRunner;
class BubbleView;


// Side of the bubble the tail sits on (the side facing the mascot).
enum moe_tail_side {
  MOE_TAIL_NONE = 0,   // pinned bubble: no tail
  MOE_TAIL_BOTTOM,     // bubble above the mascot
  MOE_TAIL_TOP,        // bubble below the mascot
  MOE_TAIL_RIGHT,      // bubble left of the mascot
  MOE_TAIL_LEFT        // bubble right of the mascot
};


class MoeBubbleWindow : public BWindow
{
public:
  static MoeBubbleWindow* Window(void);
  static MoeBubbleWindow* WindowIfExists(void);

  void ShowNear(BRect mascotFrame);
  void RepositionNear(BRect mascotFrame);
  void SetResponse(const char* text);
  void SetError(const char* text);
  void SetToolProgress(const char* toolName);
  void SetBusy(bool busy);
  // A question asked by voice and Moe's answer, added to the chat
  void AddVoiceExchange(const char* heard, const char* answer);

  // A screen point the bubble must not cover (e.g. where Moe is
  // pointing). None by default.
  void SetAvoidPoint(BPoint point);
  void ClearAvoidPoint(void);

  // Called by the bubble view
  void DragTo(BPoint where);
  void ResizeDragTo(float width, float height);
  void DragFinished(void);
  void ResizeFinished(void);
  void FollowMascot(void);
  bool IsPinned(void) const { return fPinned; }

protected:
  virtual void MessageReceived(BMessage* msg);
  virtual void DispatchMessage(BMessage* msg, BHandler* target);
  virtual bool QuitRequested(void);
  virtual void Hide(void);
  virtual void WindowActivated(bool active);
  virtual void WorkspaceActivated(int32 workspace, bool active);

private:
  MoeBubbleWindow(void);
  virtual ~MoeBubbleWindow(void);

  void _ClearResponse(void);
  void _AppendStyled(const char* text, rgb_color color, bool bold);
  void _ScrollToBottom(void);

  void _PlaceNear(BRect mascotFrame, bool forceShow);
  void _PlacePinned(BRect mascotFrame, bool forceShow);
  void _Follow(BRect mascotFrame);
  void _ComputePlacement(BRect mascotFrame, BRect* frame,
                         moe_tail_side* side, float* tailPos) const;
  BRect _UsableScreen(BRect* deskbarFrame) const;
  void _ApplyGeometry(BRect frame, moe_tail_side side, float tailPos,
                      bool forceShow);
  void _ComposeBackground(BRect newFrame);
  void _SetInsets(moe_tail_side side);

  void _LoadGeometry(void);
  void _SaveGeometry(void);

  void _ResetAutoHideTimer(void);
  void _StopAutoHideTimer(void);
  bool _CanAutoHide(void) const;

  BubbleView*   fBubbleView;
  BTextView*    fResponseView;
  BScrollView*  fScrollView;
  BTextControl* fInput;
  bool          fBusy;
  BMessageRunner* fAutoHideTimer;

  float         fBodyWidth;     // bubble body, without the tail
  float         fBodyHeight;
  bool          fPinned;        // moved by the user: stop following
  BPoint        fPinOffset;     // pinned: from the mascot's top left
  BRect         fLastOnScreenMascot;
  BRect         fLastMascotFrame;
  BPoint        fAvoidPoint;
  bool          fUnread;        // response arrived while not looked at
  bool          fHasAvoidPoint;
  bigtime_t     fAutoHideDelay; // 0 = never hide on its own
};


#endif
