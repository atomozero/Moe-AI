/*
 * MoeReminders: reminders and timers set by voice.
 */

#include "MoeReminders.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <Autolock.h>
#include <File.h>
#include <Directory.h>
#include <FindDirectory.h>
#include <Locker.h>
#include <Path.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"


namespace MoeReminders {

struct Reminder {
  time_t when;
  BString text;
};

// The client sets them, the voice controller says them: two threads
static BLocker sLock("reminders");
static const char* kFile = MOE_CONFIG_DIRECTORY "reminders";
static const int32 kMaxReminders = 50;


static std::vector<Reminder>
_Load(void)
{
  std::vector<Reminder> list;
  BFile file(kFile, B_READ_ONLY);
  off_t size;
  if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK
      || size <= 0 || size > 64 * 1024)
    return list;
  BString data;
  char* buffer = data.LockBuffer(size + 1);
  ssize_t bytes = file.Read(buffer, size);
  data.UnlockBuffer(bytes > 0 ? bytes : 0);
  int32 start = 0;
  while (start < data.Length()) {
    int32 end = data.FindFirst('\n', start);
    if (end < 0)
      end = data.Length();
    BString line;
    data.CopyInto(line, start, end - start);
    start = end + 1;
    int32 tab = line.FindFirst('\t');
    if (tab <= 0)
      continue;
    Reminder reminder;
    reminder.when = (time_t)strtoll(line.String(), NULL, 10);
    line.CopyInto(reminder.text, tab + 1, line.Length() - tab - 1);
    if (reminder.when > 0)
      list.push_back(reminder);
  }
  return list;
}


// Written aside, then put in place: a power cut leaves the old list
static bool
_Save(const std::vector<Reminder>& list)
{
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  BString data;
  for (size_t i = 0; i < list.size(); i++)
    data << (int64)list[i].when << "\t" << list[i].text << "\n";
  BString temporary(kFile);
  temporary << ".new";
  BFile file(temporary.String(), B_WRITE_ONLY | B_CREATE_FILE
                                 | B_ERASE_FILE);
  if (file.InitCheck() != B_OK
      || file.Write(data.String(), data.Length()) != data.Length()
      || file.Sync() != B_OK) {
    moe_log("remind", "cannot write the reminders");
    return false;
  }
  file.Unset();
  BEntry entry(temporary.String());
  if (entry.Rename(kFile, true) != B_OK) {
    moe_log("remind", "cannot write the reminders");
    return false;
  }
  return true;
}


static bool
_Sooner(const Reminder& a, const Reminder& b)
{
  return a.when < b.when;
}


static BString
_Clock(time_t when)
{
  struct tm local;
  localtime_r(&when, &local);
  time_t now = time(NULL);
  struct tm today;
  localtime_r(&now, &today);
  char text[40];
  if (local.tm_yday == today.tm_yday && local.tm_year == today.tm_year)
    strftime(text, sizeof(text), "%H:%M", &local);
  else
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
  return BString(text);
}


// "20", "20m", "20 min", "90s", "2h", "1.5h" from now, or "15:30"
static bool
_When(BString when, time_t now, time_t* out)
{
  when.Trim();
  when.ToLower();
  if (when.Length() == 0)
    return false;
  int32 colon = when.FindFirst(':');
  if (colon > 0) {
    int hour = atoi(when.String());
    int minute = atoi(when.String() + colon + 1);
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59)
      return false;
    // "3:30pm"
    if (strstr(when.String() + colon, "pm") != NULL && hour < 12)
      hour += 12;
    struct tm local;
    localtime_r(&now, &local);
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = 0;
    local.tm_isdst = -1;
    time_t at = mktime(&local);
    if (at != (time_t)-1 && at <= now) {
      local.tm_mday++;           // tomorrow, also across a change of hour
      local.tm_hour = hour;
      local.tm_min = minute;
      local.tm_isdst = -1;
      at = mktime(&local);
    }
    if (at == (time_t)-1)
      return false;
    *out = at;
    return true;
  }
  char* end;
  double amount = strtod(when.String(), &end);
  if (end == when.String() || !(amount > 0) || !std::isfinite(amount))
    return false;
  while (*end == ' ')
    end++;
  double seconds = amount * 60;
  if (*end == 's')
    seconds = amount;
  else if (*end == 'h' || *end == 'o')       // hours, ore
    seconds = amount * 3600;
  else if (*end == 'g' || *end == 'd')       // giorni, days
    seconds = amount * 24 * 3600;
  if (seconds < 1 || seconds > 366.0 * 24 * 3600)
    return false;
  *out = now + (time_t)(seconds + 0.5);
  return true;
}


bool
Add(const BString& target, BString& result)
{
  BString when(target), text;
  int32 bar = target.FindFirst('|');
  if (bar >= 0) {
    target.CopyInto(when, 0, bar);
    target.CopyInto(text, bar + 1, target.Length() - bar - 1);
  }
  text.Trim();
  text.ReplaceAll("\t", " ");
  text.ReplaceAll("\n", " ");
  if (text.CountChars() > 200)
    text.TruncateChars(200);
  time_t now = time(NULL);
  time_t at;
  if (!_When(when, now, &at)) {
    result.SetToFormat("\"%s\" is not a time: give minutes from now "
                       "or a time like 15:30, then | and the text.",
                       target.String());
    return false;
  }
  BAutolock locker(sLock);
  std::vector<Reminder> list = _Load();
  if ((int32)list.size() >= kMaxReminders) {
    result = "There are too many reminders: forget some first.";
    return false;
  }
  Reminder reminder = { at, text };
  list.push_back(reminder);
  std::sort(list.begin(), list.end(), _Sooner);
  if (!_Save(list)) {
    result = "The reminder could not be saved.";
    return false;
  }
  long minutes = (long)((at - now + 30) / 60);
  if (text.Length() > 0) {
    result.SetToFormat("Reminder set for %s (in %ld minutes): %s",
                       _Clock(at).String(), minutes, text.String());
  } else {
    if (at - now < 120)
      result.SetToFormat("Timer set: it rings in %ld seconds.",
                         (long)(at - now));
    else
      result.SetToFormat("Timer set: it rings at %s, in %ld minutes.",
                         _Clock(at).String(), minutes);
  }
  return true;
}


void
Put(time_t when, const BString& text)
{
  BAutolock locker(sLock);
  std::vector<Reminder> list = _Load();
  Reminder reminder = { when, text };
  list.push_back(reminder);
  std::sort(list.begin(), list.end(), _Sooner);
  _Save(list);
}


bool
List(BString& result)
{
  BAutolock locker(sLock);
  std::vector<Reminder> list = _Load();
  if (list.empty()) {
    result = "No reminders or timers are set.";
    return true;
  }
  result.SetToFormat("%d set:", (int)list.size());
  for (size_t i = 0; i < list.size(); i++) {
    result << "\n" << (int)(i + 1) << ". " << _Clock(list[i].when) << " "
           << (list[i].text.Length() > 0 ? list[i].text.String()
                                         : "(timer)");
  }
  return true;
}


bool
Forget(const BString& target, BString& result)
{
  BString what(target);
  what.Trim();
  what.ToLower();
  BAutolock locker(sLock);
  std::vector<Reminder> list = _Load();
  if (list.empty()) {
    result = "No reminders or timers are set.";
    return false;
  }
  if (what == "all" || what == "tutti" || what == "tutto") {
    result.SetToFormat("All %d forgotten.", (int)list.size());
    list.clear();
    _Save(list);
    return true;
  }
  int32 index = -1;
  if (what.Length() > 0 && isdigit((unsigned char)what[0])) {
    index = atoi(what.String()) - 1;
  } else if (what.Length() == 0 || what == "timer") {
    // The next timer, or the next of all
    for (size_t i = 0; i < list.size() && index < 0; i++) {
      if (list[i].text.Length() == 0)
        index = i;
    }
    if (index < 0 && what.Length() == 0)
      index = 0;
  } else {
    for (size_t i = 0; i < list.size() && index < 0; i++) {
      BString text(list[i].text);
      text.ToLower();
      if (text.FindFirst(what) >= 0)
        index = i;
    }
  }
  if (index < 0 || index >= (int32)list.size()) {
    result.SetToFormat("No reminder matches \"%s\".", target.String());
    return false;
  }
  result.SetToFormat("Forgotten: %s %s", _Clock(list[index].when).String(),
                     list[index].text.Length() > 0
                     ? list[index].text.String() : "(timer)");
  list.erase(list.begin() + index);
  _Save(list);
  return true;
}


bool
TakeDue(time_t now, BString& text)
{
  BAutolock locker(sLock);
  std::vector<Reminder> list = _Load();
  std::sort(list.begin(), list.end(), _Sooner);
  if (list.empty() || list[0].when > now)
    return false;
  text = list[0].text;
  moe_log("remind", "due: %s", text.Length() > 0 ? text.String()
                                                  : "(timer)");
  list.erase(list.begin());
  // Not said when it cannot be taken off: it would come every 10 s
  return _Save(list);
}


BString
Summary(void)
{
  BAutolock locker(sLock);
  std::vector<Reminder> list = _Load();
  BString summary;
  if (list.empty())
    return summary;
  summary.SetToFormat("%d reminder%s set, the next at %s", (int)list.size(),
                      list.size() == 1 ? "" : "s",
                      _Clock(list[0].when).String());
  return summary;
}

}
