/*
 * MoeReminders: reminders and timers set by voice. Moe says them aloud
 * when they are due; they are kept in settings/Moe-AI/reminders, so
 * that they survive a restart.
 */
#ifndef MOE_REMINDERS_H
#define MOE_REMINDERS_H

#include <String.h>
#include <ctime>


namespace MoeReminders {

// target is "when|what": when is minutes from now ("20", also "90s",
// "2h") or a time of day ("15:30", tomorrow if it is past); what may be
// empty, for a timer. result says what was set, for the model.
bool Add(const BString& target, BString& result);
// Puts one back, at when (a reminder that could not be said)
void Put(time_t when, const BString& text);
// The reminders set, numbered, for the model
bool List(BString& result);
// Removes one: its number in the list, part of its text, or "all"
bool Forget(const BString& target, BString& result);
// The first reminder due at now, removed from the list; its text is
// empty for a timer
bool TakeDue(time_t now, BString& text);
// A few words for the model's context: "2 reminders, the next at 15:30"
BString Summary(void);

}


#endif	// MOE_REMINDERS_H
