/*
 * MoeSystemTools: files, information and commands for the model.
 */

#include "MoeSystemTools.h"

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
#include <vector>
#include "MoeDebugLog.h"


namespace MoeSystemTools {

const char* kSchemaNames =
  ",\"find\",\"open\",\"list\",\"read\",\"info\",\"run\"";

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
    || action == "read" || action == "info" || action == "run";
}


bool
GivesResult(const BString& action)
{
  return IsTool(action) && action != "open";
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


static bool
_Info(BString& result)
{
  time_t now = time(NULL);
  char stamp[64];
  strftime(stamp, sizeof(stamp), "%A %d %B %Y, %H:%M", localtime(&now));
  result << "Now: " << stamp << ".";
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
  BString shown(result);
  if (shown.CountChars() > 200)
    shown.TruncateChars(200) << "\xe2\x80\xa6";
  moe_log("system", "%s %s: %s", action.String(), target.String(),
          shown.String());
  return done;
}

}
