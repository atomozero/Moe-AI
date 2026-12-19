/*
 * MoeSystemTools: files, information and commands for the model.
 */

#include "MoeSystemTools.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <ctime>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <FindDirectory.h>
#include <OS.h>
#include <Path.h>
#include <Query.h>
#include <Roster.h>
#include <Volume.h>
#include <VolumeRoster.h>
#include <fs_info.h>
#include <Clipboard.h>
#include <NetworkDevice.h>
#include <NetworkInterface.h>
#include <NetworkRoster.h>
#include <fcntl.h>
#include <vector>
#include "MoeDebugLog.h"
#include "MoeMemory.h"
#include "MoeReminders.h"
#include "power_managment.h"


namespace MoeSystemTools {

const char* kSchemaNames =
  ",\"find\",\"open\",\"list\",\"read\",\"info\",\"run\",\"volume\","
  "\"copy\",\"clipboard\",\"remind\",\"reminders\",\"forget\","
  "\"dictate\",\"remember\",\"unlearn\",\"check\",\"save_routine\","
  "\"routine\",\"forget_routine\"";

const char* kSimpleNames =
  ",\"volume\",\"copy\",\"remind\",\"forget\",\"dictate\","
  "\"remember\",\"unlearn\",\"check\",\"save_routine\",\"routine\","
  "\"forget_routine\"";

// The actions that need no answer back, for every model
#define SIMPLE_ACTIONS \
  "\"volume\": target is up, down, mute, unmute or a percent (\"40\"). " \
  "\"copy\": target is text to put on the clipboard; then the key " \
  "alt+v pastes it. \"remind\": a reminder or a timer, said aloud when " \
  "it is due; target is when, a bar and what: minutes from now " \
  "(\"20|take the medicine\", \"90s|\" for a timer of 90 seconds, " \
  "\"2h|...\") or a time of day (\"15:30|call Anna\"). \"forget\": " \
  "removes a reminder; target is its number, part of its text, or all. " \
  "\"dictate\": the user wants to write by voice: from now on what " \
  "they say is typed where the cursor is, until they say stop " \
  "dictation. \"remember\": the user asks you to remember something " \
  "about them or how they like things done; target is it, one short " \
  "sentence in their words; never a password or a code. When it is " \
  "about one program only, target is the program's name, a bar and the " \
  "sentence (\"StyledEdit|save letters as plain text\"): it is told " \
  "to you only while that program is in front. \"unlearn\": " \
  "removes what was remembered; target is part of it, or all. " \
  "\"check\": the user asks whether you work well (microphone, " \
  "screen, voice); target is empty and your answer is the report, so " \
  "say only a few words. \"save_routine\": the user asks you to save " \
  "or keep what you have just done for them under a name, to do it " \
  "again later (\"save it as mail\"); target is that name only, " \
  "without the word routine (\"mail\"); nothing " \
  "is clicked or typed for it. \"routine\": the user asks you to do, " \
  "run or repeat a routine they saved, by its name; target is the " \
  "name. \"forget_routine\": removes one; target is its name, or all. "

const char* kSimplePrompt =
  " Besides the screen you can also do these: " SIMPLE_ACTIONS;

const char* kPrompt =
  " You can also work with files and the system; the result comes back "
  "to you as the next step, so set \"next\" to true after these, then "
  "answer with it (after \"open\" there is nothing to wait for). "
  "\"find\": target is part of a file name; you get the "
  "paths found. \"open\": target is the path of a file or folder, which "
  "opens in its application. \"list\": target is a folder path (empty "
  "for the home folder). \"read\": target is the path of a text file. "
  "\"info\": the date, the time, free disk and memory. \"run\": target is "
  "a shell command and you get its output; the user is asked first. "
  "\"clipboard\": what is on the clipboard. \"reminders\": the "
  "reminders and timers set, numbered. " SIMPLE_ACTIONS
  "Paths start with /boot/home for the user's files (Desktop is "
  "/boot/home/Desktop).";

static const int32 kMaxFound = 15;
static const int32 kMaxListed = 50;
static const int32 kMaxRead = 3000;
static const int32 kMaxOutput = 2000;
static const char* kCommandSeconds = "20";


bool
IsTool(const BString& action)
{
  return action == "find" || action == "open" || action == "list"
    || action == "read" || action == "info" || action == "run"
    || action == "volume" || action == "copy" || action == "clipboard"
    || action == "remind" || action == "reminders" || action == "forget"
    || action == "remember" || action == "unlearn";
}


bool
GivesResult(const BString& action)
{
  return action == "find" || action == "list" || action == "read"
    || action == "info" || action == "run" || action == "clipboard"
    || action == "reminders";
}


static BString _Path(const BString& target);


bool
NeedsYes(const BString& action, const BString& target)
{
  if (action == "run")
    return true;
  if (action != "open")
    return false;
  // Opening a program or a script starts it: as a command
  struct stat st;
  BEntry entry(_Path(target).String(), true);
  return entry.GetStat(&st) == B_OK && S_ISREG(st.st_mode)
    && (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
}


static BString
_Home(void)
{
  BPath path;
  if (find_directory(B_USER_DIRECTORY, &path) != B_OK)
    return "/boot/home";
  return path.Path();
}


// A path from the model: ~ and paths without a start are in the home
// folder
static BString
_Path(const BString& target)
{
  BString path(target);
  path.Trim();
  if (path.Length() == 0)
    return _Home();
  if (path == "~" || path.StartsWith("~/"))
    path.Replace("~", _Home().String(), 1);
  else if (!path.StartsWith("/"))
    path.Prepend(_Home() << "/");
  return path;
}


// Secrets are not for the model, whatever it is asked: keys, passwords,
// SSH and GnuPG, the keyring, browser data and Moe's own settings (the
// Gemini key is there). The path is checked as given and resolved
// (links, ..); one that cannot be resolved counts as secret.
static bool
_SecretWord(const BString& path)
{
  BString lower(path);
  lower.ToLower();
  static const char* kSecret[] = { "/.ssh", "/.gnupg", "/.netrc", "/.aws",
    "api_key", "apikey", "password", "passwd", "shadow", "secret", "token",
    "credential", "cookie", "keystore", "keyring", "/settings/moe-ai",
    "/settings/pippo", "/settings/webpositive", ".pem", "id_rsa",
    "id_ed25519", "id_ecdsa", NULL };
  for (int i = 0; kSecret[i] != NULL; i++) {
    if (lower.FindFirst(kSecret[i]) >= 0)
      return true;
  }
  return false;
}


static bool
_Secret(const BString& path)
{
  if (_SecretWord(path))
    return true;
  BEntry entry(path.String(), true);
  BPath resolved;
  if (entry.GetPath(&resolved) != B_OK)
    return entry.Exists();    // nothing to give away when there is none
  return _SecretWord(resolved.Path());
}


// Text for the model and its JSON: cut at most bytes without splitting
// a character, and anything that is not UTF-8 (Latin-1 files) as '?'
static BString
_Utf8(const char* data, int32 length, int32 most)
{
  BString out;
  int32 i = 0;
  while (i < length) {
    unsigned char c = data[i];
    int32 size = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xe ? 3
      : (c >> 3) == 0x1e ? 4 : 0;
    bool valid = size > 0 && i + size <= length;
    for (int32 k = 1; valid && k < size; k++)
      valid = ((unsigned char)data[i + k] >> 6) == 0x2;
    if (!valid)
      size = 1;
    if (out.Length() + size > most)
      break;
    if (valid)
      out.Append(data + i, size);
    else
      out << '?';
    i += size;
  }
  return out;
}


// name=="*part*" in any case: [aA] for each letter
static BString
_Pattern(const BString& part)
{
  BString pattern("*");
  for (int32 i = 0; i < part.Length(); i++) {
    unsigned char c = part[i];
    if (strchr("*?[]\\\"'", c) != NULL)
      continue;
    if (isalpha(c)) {
      pattern << '[' << (char)tolower(c) << (char)toupper(c) << ']';
    } else {
      pattern << (char)c;
    }
  }
  pattern << "*";
  return pattern;
}


static bool
_Find(const BString& target, BString& result)
{
  BString part(target);
  part.Trim();
  if (part.Length() < 2) {
    result = "Give at least two letters of the name.";
    return false;
  }
  BVolume volume;
  if (BVolumeRoster().GetBootVolume(&volume) != B_OK) {
    result = "No boot volume.";
    return false;
  }
  BString predicate("name==\"");
  predicate << _Pattern(part) << "\"";
  BQuery query;
  query.SetVolume(&volume);
  query.SetPredicate(predicate.String());
  if (query.Fetch() != B_OK) {
    result = "The search failed.";
    return false;
  }
  // The user's files first: those of the system and of applications
  // after them
  std::vector<BString> home, other;
  entry_ref ref;
  int32 seen = 0;
  while ((int32)home.size() < kMaxFound && seen++ < 5000
         && query.GetNextRef(&ref) == B_OK) {
    BPath path(&ref);
    if (path.InitCheck() != B_OK)
      continue;
    BString text(path.Path());
    if (text.StartsWith("/boot/home/config/") || text.FindFirst("/.") >= 0)
      other.push_back(text);
    else if (text.StartsWith("/boot/home"))
      home.push_back(text);
    else
      other.push_back(text);
  }
  home.insert(home.end(), other.begin(), other.end());
  if (home.empty()) {
    result.SetToFormat("No file called like \"%s\".", part.String());
    return true;
  }
  result.SetToFormat("%d found:", (int)home.size());
  for (size_t i = 0; i < home.size() && (int32)i < kMaxFound; i++)
    result << "\n" << home[i];
  if ((int32)home.size() > kMaxFound)
    result << "\n\xe2\x80\xa6";
  return true;
}


static bool
_Open(const BString& target, BString& result)
{
  BString path = _Path(target);
  if (_Secret(path)) {
    result.SetToFormat("%s holds secrets: it is not opened.", path.String());
    return false;
  }
  BEntry entry(path.String(), true);
  entry_ref ref;
  if (!entry.Exists() || entry.GetRef(&ref) != B_OK) {
    result.SetToFormat("%s does not exist.", path.String());
    return false;
  }
  status_t status = be_roster->Launch(&ref);
  if (status != B_OK && status != B_ALREADY_RUNNING) {
    result.SetToFormat("%s could not be opened: %s.", path.String(),
                       strerror(status));
    return false;
  }
  result.SetToFormat("%s is open.", path.String());
  return true;
}


static bool
_List(const BString& target, BString& result)
{
  BString path = _Path(target);
  if (_Secret(path)) {
    result.SetToFormat("%s holds secrets: it is not listed.", path.String());
    return false;
  }
  BDirectory directory(path.String());
  if (directory.InitCheck() != B_OK) {
    result.SetToFormat("%s is not a folder.", path.String());
    return false;
  }
  std::vector<BString> names;
  BEntry entry;
  int32 total = 0;
  while (directory.GetNextEntry(&entry) == B_OK && total++ < 1000) {
    char name[B_FILE_NAME_LENGTH];
    if (entry.GetName(name) != B_OK || name[0] == '.')
      continue;
    BString line(name);
    if (entry.IsDirectory())
      line << "/";
    names.push_back(line);
  }
  result.SetToFormat(total > 1000 ? "%s has more than %d items:"
                     : "%s has %d items:", path.String(), (int)names.size());
  for (size_t i = 0; i < names.size() && (int32)i < kMaxListed; i++)
    result << (i == 0 ? " " : ", ") << names[i];
  if ((int32)names.size() > kMaxListed)
    result << ", \xe2\x80\xa6";
  return true;
}


static bool
_Read(const BString& target, BString& result)
{
  BString path = _Path(target);
  if (_Secret(path)) {
    result.SetToFormat("%s holds secrets: it is not read.", path.String());
    return false;
  }
  // Not a device or a pipe, which could wait forever
  BEntry entry(path.String(), true);
  if (!entry.IsFile()) {
    result.SetToFormat("%s is not a file.", path.String());
    return false;
  }
  BFile file(path.String(), B_READ_ONLY);
  off_t size = 0;
  if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK) {
    result.SetToFormat("%s cannot be read.", path.String());
    return false;
  }
  char buffer[kMaxRead + 1];
  ssize_t bytes = file.Read(buffer, kMaxRead);
  if (bytes < 0) {
    result.SetToFormat("%s cannot be read.", path.String());
    return false;
  }
  if (memchr(buffer, '\0', bytes) != NULL) {
    result.SetToFormat("%s is not a text file.", path.String());
    return false;
  }
  result.SetToFormat("%s (%lld bytes):\n", path.String(), (long long)size);
  result << _Utf8(buffer, bytes, kMaxRead);
  if (size > bytes)
    result << "\xe2\x80\xa6";
  return true;
}


// The charge of the battery, from the first power device that is one
static BString
_Battery(void)
{
  BDirectory power("/dev/power");
  BEntry entry;
  while (power.GetNextEntry(&entry) == B_OK) {
    BPath path;
    if (entry.GetPath(&path) != B_OK)
      continue;
    path.Append("0");
    int fd = open(path.Path(), O_RDONLY);
    if (fd < 0)
      continue;
    uint32 magic = 0;
    acpi_battery_info info;
    acpi_extended_battery_info extended;
    BString text;
    if (ioctl(fd, IDENTIFY_DEVICE, &magic, sizeof(magic)) == 0
        && magic == kMagicACPIBatteryID
        && ioctl(fd, GET_BATTERY_INFO, &info, sizeof(info)) == 0
        && ioctl(fd, GET_EXTENDED_BATTERY_INFO, &extended,
                 sizeof(extended)) == 0) {
      uint32 full = extended.last_full_charge > 0
        && extended.last_full_charge != (uint32)-1
        ? extended.last_full_charge : extended.design_capacity;
      if (full > 0 && full != (uint32)-1 && info.capacity != (uint32)-1) {
        int percent = std::min(100, (int)(info.capacity * 100.0 / full
                                          + 0.5));
        text.SetToFormat("Battery %d%%", percent);
        if ((info.state & BATTERY_CHARGING) != 0)
          text << ", charging";
        else if ((info.state & BATTERY_DISCHARGING) != 0)
          text << ", on battery";
        else
          text << ", plugged in";
        if ((info.state & BATTERY_CRITICAL_STATE) != 0)
          text << ", critically low";
      } else if (info.state == 0) {
        text = "No battery in it";
      }
    }
    close(fd);
    if (text.Length() > 0)
      return text;
  }
  return BString();
}


// The wireless network, if there is one
static BString
_Wireless(bool withName)
{
  BNetworkRoster& roster = BNetworkRoster::Default();
  BNetworkInterface interface;
  uint32 cookie = 0;
  bool wireless = false;
  while (roster.GetNextInterface(&cookie, interface) == B_OK) {
    BNetworkDevice device(interface.Name());
    if (!device.IsWireless())
      continue;
    wireless = true;
    uint32 networkCookie = 0;
    wireless_network network;
    if (device.GetNextAssociatedNetwork(networkCookie, network) == B_OK) {
      BString text;
      // signal_strength is what the driver gives, not a percent on
      // every one: left out
      if (withName)
        text.SetToFormat("Wi-Fi: connected to %s", network.name);
      else
        text = "Wi-Fi: connected";
      return text;
    }
  }
  return wireless ? BString("Wi-Fi: not connected") : BString();
}


BString
Status(bool withNames)
{
  BString status = _Battery();
  BString wireless = _Wireless(withNames);
  if (wireless.Length() > 0)
    status << (status.Length() > 0 ? "; " : "") << wireless;
  BString reminders = MoeReminders::Summary();
  if (reminders.Length() > 0)
    status << (status.Length() > 0 ? "; " : "") << reminders;
  return status;
}


static bool
_Info(BString& result)
{
  time_t now = time(NULL);
  char stamp[64];
  struct tm local;
  strftime(stamp, sizeof(stamp), "%A %d %B %Y, %H:%M",
           localtime_r(&now, &local));
  result << "Now: " << stamp << ".";
  BString status = Status();
  if (status.Length() > 0)
    result << " " << status << ".";
  bigtime_t up = system_time() / 1000000;
  result << " Up for " << (int)(up / 3600) << " h " << (int)(up / 60 % 60)
         << " min.";
  system_info info;
  if (get_system_info(&info) == B_OK) {
    double total = info.max_pages * (double)B_PAGE_SIZE / (1024 * 1024);
    double used = info.used_pages * (double)B_PAGE_SIZE / (1024 * 1024);
    BString line;
    line.SetToFormat(" Memory: %.0f MB used of %.0f MB. %d CPUs.", used,
                     total, (int)info.cpu_count);
    result << line;
  }
  fs_info fs;
  BVolume volume;
  if (BVolumeRoster().GetBootVolume(&volume) == B_OK
      && fs_stat_dev(volume.Device(), &fs) == 0) {
    BString line;
    line.SetToFormat(" Disk: %.1f GB free of %.1f GB.",
                     fs.free_blocks * (double)fs.block_size / 1e9,
                     fs.total_blocks * (double)fs.block_size / 1e9);
    result << line;
  }
  return true;
}


// The shell gets the command as one word, between single quotes
static BString
_Quote(const BString& command)
{
  BString quoted(command);
  quoted.ReplaceAll("'", "'\\''");
  quoted.Prepend("'");
  quoted << "'";
  return quoted;
}


static bool
_Command(const BString& target, BString& result)
{
  BString command(target);
  command.Trim();
  if (command.Length() == 0) {
    result = "No command.";
    return false;
  }
  // The output goes to a file: a program left running in the
  // background would keep a pipe open, and Moe waiting, for as long as
  // it lives
  char outName[] = "/tmp/moe-command-XXXXXX";
  int outFd = mkstemp(outName);
  if (outFd < 0) {
    result = "The command could not start.";
    return false;
  }
  close(outFd);
  BString line("cd ");
  line << _Quote(_Home()) << " && timeout -s KILL " << kCommandSeconds
       << " /bin/sh -c " << _Quote(command) << " > " << outName
       << " 2>&1 < /dev/null";
  int status = system(line.String());
  int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  BString output;
  BFile out(outName, B_READ_ONLY);
  char buffer[kMaxOutput];
  ssize_t bytes = out.InitCheck() == B_OK ? out.Read(buffer, kMaxOutput) : 0;
  off_t size = 0;
  out.GetSize(&size);
  unlink(outName);
  if (bytes > 0)
    output = _Utf8(buffer, bytes, kMaxOutput);
  if (size > bytes)
    output << "\xe2\x80\xa6";
  output.Trim();
  if (code == 137 || code == 124)
    result.SetToFormat("Stopped after %s s.", kCommandSeconds);
  else
    result.SetToFormat("Exit code %d.", code);
  if (output.Length() > 0)
    result << " Output:\n" << output;
  else
    result << " No output.";
  return code == 0;
}


// The system volume, in dB, from setvolume: "Current volume: -36 (min =
// -60, max = 18)"
static bool
_ReadVolume(BString command, double* volume, double* low, double* high)
{
  command << " 2>&1";
  FILE* pipe = popen(command.String(), "r");
  if (pipe == NULL)
    return false;
  char line[256] = "";
  bool found = false;
  while (fgets(line, sizeof(line), pipe) != NULL) {
    float v, l, h;
    if (sscanf(line, "Current volume: %f (min = %f, max = %f)", &v, &l, &h)
        == 3) {
      *volume = v;
      *low = l;
      *high = h;
      found = true;
    }
  }
  pclose(pipe);
  return found;
}


static int
_Percent(double volume, double low, double high)
{
  return high > low ? (int)((volume - low) * 100 / (high - low) + 0.5) : 0;
}


static bool
_Volume(const BString& target, BString& result)
{
  BString what(target);
  what.Trim();
  what.ToLower();
  what.RemoveAll("%");
  double volume, low, high;
  if (!_ReadVolume("setvolume", &volume, &low, &high)) {
    result = "The volume cannot be read.";
    return false;
  }
  BString command("setvolume ");
  if (what == "mute" || what == "off" || what == "muto")
    command << "-m";
  else if (what == "unmute" || what == "on")
    command << "-u";
  else if (what == "up" || what == "su" || what == "louder")
    command << "-u; setvolume -i 6";
  else if (what == "down" || what == "giu" || what == "quieter")
    command << "-d 6";
  else if (what.Length() > 0 && isdigit((unsigned char)what[0])) {
    int percent = std::max(0, std::min(100, atoi(what.String())));
    BString number;
    number.SetToFormat("-u; setvolume %.0f", low + (high - low) * percent
                                              / 100.0);
    command << number;
  } else {
    result.SetToFormat("\"%s\": say up, down, mute, unmute or a percent.",
                       target.String());
    return false;
  }
  if (system(command.Append(" > /dev/null 2>&1").String()) != 0
      || !_ReadVolume("setvolume", &volume, &low, &high)) {
    result = "The volume could not be set.";
    return false;
  }
  if (what == "mute" || what == "off" || what == "muto")
    result.SetToFormat("Muted (the volume stays at %d%%).",
                       _Percent(volume, low, high));
  else
    result.SetToFormat("Volume %d%%.", _Percent(volume, low, high));
  return true;
}


static bool
_Clipboard(BString& result)
{
  if (be_clipboard == NULL || !be_clipboard->Lock()) {
    result = "The clipboard cannot be read.";
    return false;
  }
  const char* text = NULL;
  ssize_t size = 0;
  BMessage* data = be_clipboard->Data();
  if (data != NULL)
    data->FindData("text/plain", B_MIME_TYPE, (const void**)&text, &size);
  if (text != NULL && size > 0) {
    result.SetToFormat("The clipboard holds %ld bytes of text:\n",
                       (long)size);
    result << _Utf8(text, size, kMaxRead);
  } else {
    result = "The clipboard holds no text.";
  }
  be_clipboard->Unlock();
  return true;
}


static bool
_Copy(const BString& target, BString& result)
{
  if (target.Length() == 0) {
    result = "No text to copy.";
    return false;
  }
  if (be_clipboard == NULL || !be_clipboard->Lock()) {
    result = "The clipboard cannot be used.";
    return false;
  }
  be_clipboard->Clear();
  BMessage* data = be_clipboard->Data();
  status_t status = data != NULL
    ? data->AddData("text/plain", B_MIME_TYPE, target.String(),
                    target.Length())
    : B_ERROR;
  if (status == B_OK)
    status = be_clipboard->Commit();
  be_clipboard->Unlock();
  if (status != B_OK) {
    result = "The text could not be copied.";
    return false;
  }
  result.SetToFormat("Copied %d characters.", (int)target.CountChars());
  return true;
}


bool
List(const char* path, BString& result)
{
  return _List(BString(path), result);
}


bool
Run(const BString& action, const BString& target, BString& result)
{
  result = "";
  bool done = false;
  if (action == "find")
    done = _Find(target, result);
  else if (action == "open")
    done = _Open(target, result);
  else if (action == "list")
    done = _List(target, result);
  else if (action == "read")
    done = _Read(target, result);
  else if (action == "info")
    done = _Info(result);
  else if (action == "run")
    done = _Command(target, result);
  else if (action == "volume")
    done = _Volume(target, result);
  else if (action == "clipboard")
    done = _Clipboard(result);
  else if (action == "copy")
    done = _Copy(target, result);
  else if (action == "remind")
    done = MoeReminders::Add(target, result);
  else if (action == "reminders")
    done = MoeReminders::List(result);
  else if (action == "forget")
    done = MoeReminders::Forget(target, result);
  else if (action == "remember")
    done = MoeMemory::Add(target, result);
  else if (action == "unlearn")
    done = MoeMemory::Forget(target, result);
  BString shown(result);
  if (shown.CountChars() > 200)
    shown.TruncateChars(200) << "\xe2\x80\xa6";
  moe_log("system", "%s %s: %s", action.String(), target.String(),
          shown.String());
  return done;
}

}
