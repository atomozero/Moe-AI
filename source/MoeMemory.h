/*
 * MoeMemory: what the user asks Moe to remember ("remember that I write
 * my letters in StyledEdit"), told to the model with every question, so
 * that the user does not have to say it again. A few short sentences in
 * the user's own words, kept in settings/Moe-AI/memory, readable by the
 * user only; passwords, codes and long numbers are never kept.
 */
#ifndef MOE_MEMORY_H
#define MOE_MEMORY_H

#include <String.h>


namespace MoeMemory {

// Keeps a sentence; result says what happened, for the log. False, with
// result "secret", for something that looks like a password or a code
bool    Add(const BString& text, BString& result);
// Removes the sentences that contain what, or all of them with "all"
bool    Forget(const BString& what, BString& result);
// A password, a PIN, a card, an account or a long number: never kept,
// and not sent again with the next questions
bool    LooksSecret(const BString& text);
// For the model's context: the sentences kept, or nothing
BString Context(void);

}


#endif	// MOE_MEMORY_H
