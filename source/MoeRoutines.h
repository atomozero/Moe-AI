/*
 * MoeRoutines: tasks Moe has done, saved under a name the user says
 * ("save what you did as mail") and done again by that name, as
 * freefall's routines: each step is kept by what it pressed, not by its
 * place, and found again on the screen as it is then. Kept in
 * settings/Moe-AI/routines, readable by the user only.
 */
#ifndef MOE_ROUTINES_H
#define MOE_ROUTINES_H

#include <String.h>
#include <vector>


namespace MoeRoutines {

struct Step {
  BString action;   // click, double_click, right_click, key, type,
                    // append, open_app, switch_to
  BString target;   // the keys, the text, the program or the window
  BString label;    // a click: the control it pressed
};

static const int32 kMaxSteps = 12;

bool    Save(const BString& name, const std::vector<Step>& steps,
             BString& result);
bool    Load(const BString& name, std::vector<Step>& steps);
bool    Forget(const BString& name, BString& result);
// The names saved, for the model's context: "mail, good morning"
BString Names(void);

}


#endif	// MOE_ROUTINES_H
