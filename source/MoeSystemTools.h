/*
 * MoeSystemTools: what Moe can do on the system for a user who cannot
 * use the mouse or keyboard, besides clicking and typing: find files,
 * open them, list a folder, read a text file, tell the time, the free
 * disk and memory, and run a shell command (after a spoken yes). Each
 * gives a short text, which goes back to the model for its next step.
 */
#ifndef MOE_SYSTEM_TOOLS_H
#define MOE_SYSTEM_TOOLS_H

#include <String.h>


namespace MoeSystemTools {

// "find", "open", "list", "read", "info", "run"
bool IsTool(const BString& action);
// Whether its result is for the model to answer with: all but "open"
bool GivesResult(const BString& action);
// Commands, and opening a program, change things: they wait for a yes
bool NeedsYes(const BString& action, const BString& target);
// Does it; result gets what came of it, for the model
bool Run(const BString& action, const BString& target, BString& result);

// A folder's items, as "list" gives them, without a line in the log
bool List(const char* path, BString& result);

// The action names, for the schema enum: ,"find",...
extern const char* kSchemaNames;
// What each does, for the prompt
extern const char* kPrompt;

}


#endif	// MOE_SYSTEM_TOOLS_H
