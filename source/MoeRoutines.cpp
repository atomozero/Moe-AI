/*
 * MoeRoutines: tasks saved under a name, done again by voice.
 */


#include "MoeRoutines.h"

#include <Autolock.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <Locker.h>
#include <StringList.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"


static const char* kFile = MOE_CONFIG_DIRECTORY "routines";
static const int32 kMaxRoutines = 20;
static BLocker sLock("moe routines");


// One line a step: name, action, target, label, with tabs between
static BString
_Clean(const BString& text)
{
  BString clean(text);
  clean.ReplaceAll('\t', ' ');
  clean.ReplaceAll('\n', ' ');
  clean.Trim();
  return clean;
}


static BString
_Key(const BString& name)
{
  BString key(_Clean(name));
  key.ToLower();
  key.RemoveSet("\"'.,!?");
  key.Trim();
  return key;
}


static BStringList
_Lines(void)
{
  BStringList lines;
  BFile file(kFile, B_READ_ONLY);
  off_t size;
  if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK
      || size <= 0 || size > 256 * 1024)
    return lines;
  BString data;
  char* buffer = data.LockBuffer(size + 1);
  ssize_t got = file.Read(buffer, size);
  data.UnlockBuffer(got > 0 ? got : 0);
  data.Split("\n", true, lines);
  return lines;
}


static BString
_NameOf(const BString& line)
{
  BString name;
  int32 tab = line.FindFirst('\t');
  if (tab > 0)
    line.CopyInto(name, 0, tab);
  return name;
}


static bool
_Write(const BStringList& lines)
{
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  BString data;
  for (int32 i = 0; i < lines.CountStrings(); i++)
    data << lines.StringAt(i) << "\n";
  BString temporary(kFile);
  temporary << ".new";
  BFile file(temporary.String(), B_WRITE_ONLY | B_CREATE_FILE
                                 | B_ERASE_FILE);
  if (file.InitCheck() != B_OK || file.SetPermissions(0600) != B_OK
      || file.Write(data.String(), data.Length()) != data.Length()
      || file.Sync() != B_OK) {
    moe_log("routine", "cannot write the routines");
    return false;
  }
  file.Unset();
  BEntry entry(temporary.String());
  return entry.Rename(kFile, true) == B_OK;
}


bool
MoeRoutines::Save(const BString& name, const std::vector<Step>& steps,
                  BString& result)
{
  BString key = _Key(name);
  if (key.Length() == 0 || steps.empty()) {
    result = "Nothing to save.";
    return false;
  }
  BAutolock lock(sLock);
  BStringList lines = _Lines();
  BStringList kept, names;
  for (int32 i = 0; i < lines.CountStrings(); i++) {
    BString other = _NameOf(lines.StringAt(i));
    if (other == key)
      continue;                         // saved again: the new one wins
    kept.Add(lines.StringAt(i));
    if (!names.HasString(other))
      names.Add(other);
  }
  if (names.CountStrings() >= kMaxRoutines) {
    result = "Too many routines.";
    return false;
  }
  for (size_t i = 0; i < steps.size() && (int32)i < kMaxSteps; i++) {
    BString line;
    line << key << "\t" << _Clean(steps[i].action) << "\t"
         << _Clean(steps[i].target) << "\t" << _Clean(steps[i].label);
    kept.Add(line);
  }
  if (!_Write(kept)) {
    result = "The routine could not be saved.";
    return false;
  }
  result.SetToFormat("Saved \"%s\": %d steps.", key.String(),
                     (int)std::min((int32)steps.size(), kMaxSteps));
  return true;
}


bool
MoeRoutines::Load(const BString& name, std::vector<Step>& steps)
{
  steps.clear();
  BString key = _Key(name);
  BAutolock lock(sLock);
  BStringList lines = _Lines();
  for (int32 i = 0; i < lines.CountStrings(); i++) {
    BStringList fields;
    lines.StringAt(i).Split("\t", false, fields);
    if (fields.CountStrings() < 4 || fields.StringAt(0) != key)
      continue;
    Step step;
    step.action = fields.StringAt(1);
    step.target = fields.StringAt(2);
    step.label = fields.StringAt(3);
    steps.push_back(step);
  }
  return !steps.empty();
}


bool
MoeRoutines::Forget(const BString& name, BString& result)
{
  BString key = _Key(name);
  BAutolock lock(sLock);
  BStringList lines = _Lines(), kept;
  for (int32 i = 0; i < lines.CountStrings(); i++) {
    if (_NameOf(lines.StringAt(i)) != key && key != "all")
      kept.Add(lines.StringAt(i));
  }
  if (kept.CountStrings() == lines.CountStrings()) {
    result = "No routine like that.";
    return false;
  }
  if (!_Write(kept)) {
    result = "The routines could not be saved.";
    return false;
  }
  result = "Forgotten.";
  return true;
}


BString
MoeRoutines::Names(void)
{
  BAutolock lock(sLock);
  BStringList lines = _Lines(), names;
  for (int32 i = 0; i < lines.CountStrings(); i++) {
    BString name = _NameOf(lines.StringAt(i));
    if (name.Length() > 0 && !names.HasString(name))
      names.Add(name);
  }
  return names.Join(", ");
}
