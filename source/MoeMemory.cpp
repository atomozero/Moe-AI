/*
 * MoeMemory: what the user asks Moe to remember.
 */


#include "MoeMemory.h"

#include <ctype.h>
#include <string.h>
#include <sys/stat.h>
#include <Autolock.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <Locker.h>
#include <StringList.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"


static const char* kFile = MOE_CONFIG_DIRECTORY "memory";
static const int32 kMaxSentences = 20;
static const int32 kMaxChars = 200;
static BLocker sLock("moe memory");


static BStringList
_Load(void)
{
  BStringList list;
  BFile file(kFile, B_READ_ONLY);
  off_t size;
  if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK
      || size <= 0 || size > 64 * 1024)
    return list;
  BString data;
  char* buffer = data.LockBuffer(size + 1);
  ssize_t got = file.Read(buffer, size);
  data.UnlockBuffer(got > 0 ? got : 0);
  data.Split("\n", true, list);
  return list;
}


// Written aside, then put in place; only the user can read it
static bool
_Save(const BStringList& list)
{
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  BString data;
  for (int32 i = 0; i < list.CountStrings(); i++)
    data << list.StringAt(i) << "\n";
  BString temporary(kFile);
  temporary << ".new";
  BFile file(temporary.String(), B_WRITE_ONLY | B_CREATE_FILE
                                 | B_ERASE_FILE);
  if (file.InitCheck() != B_OK || file.SetPermissions(0600) != B_OK
      || file.Write(data.String(), data.Length()) != data.Length()
      || file.Sync() != B_OK) {
    moe_log("memory", "cannot write the memory");
    return false;
  }
  file.Unset();
  BEntry entry(temporary.String());
  if (entry.Rename(kFile, true) != B_OK) {
    moe_log("memory", "cannot write the memory");
    return false;
  }
  return true;
}


// A password, a PIN, a card or a bank account: not to be kept, nor sent
// to the model with every question
bool
MoeMemory::LooksSecret(const BString& text)
{
  static const char* kWords[] = {
    "password", "passwd", "parola d'ordine", "pin", "puk", "iban",
    "cvv", "carta di credito", "credit card", "codice segreto",
    "secret", "token", "api key", "chiave api", "otp", NULL };
  BString lower(text);
  lower.ToLower();
  for (int32 i = 0; kWords[i] != NULL; i++) {
    int32 at = lower.FindFirst(kWords[i]);
    if (at < 0)
      continue;
    // Whole words only: "pin" is not "spingi"
    int32 end = at + strlen(kWords[i]);
    bool before = at == 0 || !isalpha((uint8)lower[at - 1]);
    bool after = end >= lower.Length() || !isalpha((uint8)lower[end]);
    if (before && after)
      return true;
  }
  // Five digits or more in a row: a code, an account, a card
  int32 digits = 0;
  for (int32 i = 0; i < text.Length(); i++) {
    digits = isdigit((uint8)text[i]) ? digits + 1 : 0;
    if (digits >= 5)
      return true;
  }
  return false;
}


// A note about one program is kept as "@Program\tsentence"
static bool
_AppNote(const BString& line, BString* app, BString* sentence)
{
  int32 tab = line.FindFirst('\t');
  if (!line.StartsWith("@") || tab < 2)
    return false;
  line.CopyInto(*app, 1, tab - 1);
  line.CopyInto(*sentence, tab + 1, line.Length() - tab - 1);
  return true;
}


bool
MoeMemory::Add(const BString& text, BString& result)
{
  BString sentence(text);
  sentence.ReplaceAll('\n', ' ');
  sentence.ReplaceAll('\t', ' ');
  sentence.Trim();
  BString app;
  int32 bar = sentence.FindFirst('|');
  if (bar > 0) {
    sentence.CopyInto(app, 0, bar);
    sentence.Remove(0, bar + 1);
    app.RemoveSet("@");
    app.Trim();
    sentence.Trim();
  }
  if (sentence.Length() == 0) {
    result = "Nothing to remember.";
    return false;
  }
  if (LooksSecret(sentence)) {
    result = "secret";
    return false;
  }
  if (sentence.CountChars() > kMaxChars)
    sentence.TruncateChars(kMaxChars);
  if (app.Length() > 0)
    sentence.Prepend(BString("@") << app << "\t");

  BAutolock lock(sLock);
  BStringList list = _Load();
  if (list.HasString(sentence, true)) {
    result = "Already remembered.";
    return true;
  }
  list.Add(sentence);
  while (list.CountStrings() > kMaxSentences)
    list.Remove(0);                    // the oldest goes
  if (!_Save(list)) {
    result = "The memory could not be saved.";
    return false;
  }
  result = "Remembered.";
  return true;
}


bool
MoeMemory::Forget(const BString& what, BString& result)
{
  BString key(what);
  key.Trim();
  BAutolock lock(sLock);
  BStringList list = _Load();
  int32 before = list.CountStrings();
  BString lower(key);
  lower.ToLower();
  if (lower == "all" || lower == "tutto") {
    list.MakeEmpty();
  } else if (key.Length() > 0) {
    for (int32 i = list.CountStrings() - 1; i >= 0; i--) {
      if (list.StringAt(i).IFindFirst(key) >= 0)
        list.Remove(i);
    }
  }
  int32 removed = before - list.CountStrings();
  if (removed == 0) {
    result = "Nothing like that is remembered.";
    return false;
  }
  if (!_Save(list)) {
    result = "The memory could not be saved.";
    return false;
  }
  result.SetToFormat("Forgotten: %d.", (int)removed);
  return true;
}


BString
MoeMemory::Context(const BString& appName)
{
  BAutolock lock(sLock);
  BStringList list = _Load();
  BString general, notes;
  for (int32 i = 0; i < list.CountStrings(); i++) {
    BString app, sentence;
    if (!_AppNote(list.StringAt(i), &app, &sentence))
      general << " - " << list.StringAt(i);
    else if (appName.Length() > 0 && (appName.IFindFirst(app) >= 0
                                      || app.IFindFirst(appName) >= 0))
      notes << " - " << sentence;
  }
  BString context;
  if (general.Length() > 0)
    context << "[What the user asked you to remember:" << general << "]";
  if (notes.Length() > 0) {
    if (context.Length() > 0)
      context << "\n";
    context << "[About " << appName << ", the program in front, the user "
               "asked you to remember:" << notes << "]";
  }
  return context;
}
