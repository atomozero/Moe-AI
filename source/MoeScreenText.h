/*
 * MoeScreenText: the screen in words, for a model that does not see it.
 * The visible windows from the front one, then the controls and the
 * menus of the front window, each with an id (w1, c1, m1) the model
 * answers with; Moe then finds the place, or runs the menu command.
 * Read from the app_server's window list and with scripting, in some
 * tens of milliseconds. Used from one thread at a time.
 */
#ifndef MOE_SCREEN_TEXT_H
#define MOE_SCREEN_TEXT_H

#include <OS.h>
#include <Rect.h>
#include <String.h>
#include <vector>


namespace MoeScreenText {

struct Item {
  BString id;
  BString label;                 // a window's title, a control's label
  BRect   frame;                 // on the screen; not valid for menus
  BRect   hint;                  // a menu item: about where its menu is
  team_id team;                  // the window it is in
  port_id port;
  int32   token;
  std::vector<int32> menu;       // a menu item: indices from the bar
};

// Reads the screen, in about budget microseconds at most: the text for
// the model, and the items Find() knows until the next call
BString  Describe(bigtime_t budget = 600000);
bool     Find(const BString& id, Item* item);
// Runs the command of a menu item, as if chosen with the mouse
status_t RunMenu(const Item& item);
// Commands that delete, close, quit or overwrite: not done without a
// spoken yes
bool     IsDangerous(const BString& label);
// The label of a control of the front window that deletes, closes or
// overwrites, from the last Describe(): Enter may press it
BString  DangerousControl(void);
// Brings a window of the list to the front
status_t Activate(const Item& item);

}


#endif	// MOE_SCREEN_TEXT_H
