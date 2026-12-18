// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Copyright (C) 2001
//  Okada Jun (yun@be-in.org)
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, write to the Free Software
//  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
//
//  Moe is window sitter running on BeOS Intel and PPC,
//  originally designed and developed by Okada Jun in 2001.
//  http://www.be-in.org/~yun/
//


#include <cstdio>
#include <cstdlib>
#include <getopt.h>
#include <String.h>
#include <Application.h>
#include <AboutWindow.h>
#include <Roster.h>
#include <AppFileInfo.h>
#include <Directory.h>
#include <File.h>
#include <Entry.h>
#include <Path.h>
#include <fs_attr.h>
#include <Alert.h>
#include <Catalog.h>
#include <NodeInfo.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"
#include "MoeUtils.h"
#include "MoeConsole.h"
#include "MoeMascot.h"
#include "MoeMascotManager.h"
#include "MoeProperty.h"
#include "MoeAppUtils.h"
#include "MoeActiveWindowWatcher.h"
#include "MoeBubbleWindow.h"
#include "MoePointerMarker.h"
#include "MoeClaudeClient.h"
#include "MoeVoice.h"
#include "MoeSettingsWindow.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Command line strings"

static const char *kPippoSignature = "application/x-vnd.Hay-Pippo";

static const char *
sHelp =
B_TRANSLATE("Usage: Moe [options] [files]\n"
"Options: [default in brackets after descriptions]\n"
"Configuration:\n"
"  --help                print this message\n"
"Animation:\n"
"  --add-anime=ANIME     add anime named ANIME to primary image file\n"
"  --delete-anime=ANIME  delete anime named ANIME from mascot files\n"
"  --wait=WAIT           set anime wait to WAIT\n"
"                        [10]\n"
"Files:\n"
"  --info                show mascot file information\n"
"Voice:\n"
"  --listen              talk to Moe (as a click on her does)\n"
"\n")
;


class MoeApplication : public BApplication
{
public:
  MoeApplication(void);
  virtual ~MoeApplication(void);

protected:  
  virtual void RefsReceived(BMessage *msg);
  virtual void ArgvReceived(int32 argc, char **argv);
  virtual void ReadyToRun(void);
  virtual void AboutRequested(void);
  virtual bool QuitRequested(void);
  virtual void MessageReceived(BMessage *msg);

private:
  MoeMascotManager mMascotManager;
  // Files or a command were given: no default mascot then
  bool mGotArguments;
};



MoeApplication::MoeApplication(void)
  : BApplication(MOE_APP_SIGNATURE),
    mGotArguments(false)
{
}


MoeApplication::~MoeApplication(void)
{
}


void
MoeApplication::RefsReceived(BMessage *msg)
{
  entry_ref ref;
  int i;

  mGotArguments = true;
  for (i = 0; msg->FindRef("refs", i, &ref) == B_OK; i++)
    mMascotManager.Open(ref);
}


void
MoeApplication::ArgvReceived(int32 argc, char **argv)
{
  const char *cwd;
  BPath path;
  BList entries;
  entry_ref entry;
  int i;

  int wait, c;
  enum {OPEN, ADD, DELETE, INFO} mode;
  BString animeName;
  static struct option
    long_options[] = {
      {"add-anime", 1, 0, 'a'},
      {"delete-anime", 1, 0, 'd'},
      {"info", 0, 0, 'i'},
      {"help", 0, 0, 'h'},
      {"wait", 1, 0, 'w'},
      {"listen", 0, 0, 'l'},
      {0, 0, 0, 0},
    };

  ::optind = 0;
  wait = 10;
  mode = OPEN;

  while (1)
    {
      c = ::getopt_long(argc, argv, "a:d:w:ih", long_options, NULL);

      if (c == -1)
	break;

      switch (c) 
	{
	case 'a':
	  if (mode != OPEN)
	    {
	      MoeConsole::Printf(B_TRANSLATE("overlapping mode specific options.\n\n"));
	      return;
	    }
	  mode = ADD;
	  animeName = ::optarg;
  	  break;

	case 'd':
	  if (mode != OPEN)
	    {
	      MoeConsole::Printf(B_TRANSLATE("overlapping mode specific options.\n\n"));
	      return;
	    }
	  mode = DELETE;
	  animeName = ::optarg;
  	  break;
	  
	case 'i':
	  if (mode != OPEN)
	    {
	      MoeConsole::Printf(B_TRANSLATE("overlapping mode specific options.\n\n"));
	      return;
	    }
	  mode = INFO;
  	  break;
	  
	case 'w':
	  wait = ::atoi(::optarg);
	  break;

	case 'l':
	  // From a keyboard shortcut: same as a click on Moe
	  this->PostMessage(MOE_VOICE_TOGGLE);
	  return;

	case 'h':
	  MoeConsole::Printf(sHelp);
	  break;

	default:
	  MoeConsole::Printf(B_TRANSLATE("unknown option.\n\n"));
	  return;
	}
    }
  
  if (this->CurrentMessage()->FindString("cwd", &cwd) != B_OK)
    return;
  if (mode != OPEN || optind < argc)
    mGotArguments = true;

  for (i = optind; i < argc; i++)
    {
      if (argv[i][0] == '/')
	{
	  path.SetTo(argv[i]);
	}
      else
	{
	  path.SetTo(cwd);
	  path.Append(argv[i]);
	}

      if (path.InitCheck() != B_NO_ERROR)
	continue;

      ::get_ref_for_path(path.Path(), &entry);
      entries.AddItem(new entry_ref(entry));
    }

  switch (mode)
    {
    default:
      for (i = 0; i < entries.CountItems(); i++)
	mMascotManager.Open(*reinterpret_cast<entry_ref*>(entries.ItemAt(i)));
      break;

    case ADD:
      MoeAppUtils::AddAnime(&entries, animeName.String(), wait);
      break;

    case DELETE:
      MoeAppUtils::DeleteAnime(&entries, animeName.String());
      break;

    case INFO:
      MoeAppUtils::Info(&entries);
      break;
    }

  for (i = 0; i < entries.CountItems(); i++)
    delete reinterpret_cast<entry_ref*>(entries.ItemAt(i));
}



void
MoeApplication::ReadyToRun(void)
{
  // Started from Deskbar or Tracker: open the default mascot
  if (! mGotArguments && mMascotManager.CountMascots() == 0)
    {
      BPath path = MoeAppUtils::MascotsPath();
      path.Append("moe.png");
      entry_ref ref;
      if (get_ref_for_path(path.Path(), &ref) == B_OK
	  && BEntry(&ref).Exists())
	mMascotManager.Open(ref);
    }

  // Moe sees the screen through Pippo
  if (mMascotManager.CountMascots() > 0
      && ! be_roster->IsRunning(kPippoSignature))
    {
      status_t status = be_roster->Launch(kPippoSignature);
      moe_log("app", "starting Pippo: %s", strerror(status));
    }
  MoeDebugLog::RestoreWindow();
  // The wake word, if it is on
  MoeVoiceController::Controller()->PostMessage(MOE_WAKE_RELOAD);
  moe_log("app", "Moe-AI started, %" B_PRId32 " mascot(s)",
          mMascotManager.CountMascots());

  this->PostMessage(MOE_EXAMINE_QUIT_REQUESTED);

  MoeActiveWindowWatcher::Watcher()->Run();
}

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Application About dialog box"

void
MoeApplication::AboutRequested(void)
{
  BAboutWindow* about = new BAboutWindow(B_TRANSLATE_SYSTEM_NAME("Moe-AI"),
  	MOE_APP_SIGNATURE);
  const char* authors [] = {
  	B_TRANSLATE("Okada Jun (original programming)"),
  	B_TRANSLATE("Yu-Ki (illustration)"),
  	"Cafeina",
  	B_TRANSLATE("atomozero (AI chat integration)"),
  	NULL
  };
  const char* extraCopyrights [] = {
  	"2021 Cafeina",
  	"2026 atomozero",
  	NULL
  };
  const char* thanks [] = {
  	"Toyoshima",
  	"Yu-Ki",
  	NULL
  };

  about->AddCopyright(2001, "Okada Jun", extraCopyrights);
  about->AddAuthors(authors);
  about->AddSpecialThanks(thanks);
  about->AddExtraInfo(B_TRANSLATE("Moe - AI Desktop Mascot for Haiku"));
  about->AddDescription(B_TRANSLATE(
  	"Moe is a desktop mascot that sits on your active window.\n"
  	"Double-click to chat with Moe, powered by Claude AI.\n"));
  about->Show();
}


bool
MoeApplication::QuitRequested(void)
{
  MoeActiveWindowWatcher::Watcher()->Stop();
  
  while (mMascotManager.CountMascots() > 0)
    mMascotManager.Close(mMascotManager.MascotAt(0));

  return BApplication::QuitRequested();
}


void
MoeApplication::MessageReceived(BMessage *msg)
{
  switch (msg->what)
    {
    default:
      BApplication::MessageReceived(msg);
      break;

    case MOE_MASCOT_REPLACE:
      {
	entry_ref ref;
	if (msg->FindRef("refs", &ref) == B_OK) {
	  while (mMascotManager.CountMascots() > 0)
	    mMascotManager.Close(mMascotManager.MascotAt(0));
	  mMascotManager.Open(ref);
	}
	break;
      }

    case MOE_MASCOT_TOGGLE:
      {
	entry_ref ref;
	if (msg->FindRef("refs", &ref) != B_OK)
	  break;

	MoeMascot *existing = mMascotManager.FindByRef(ref);
	if (existing) {
	  if (mMascotManager.CountMascots() > 1)
	    mMascotManager.Close(existing);
	} else {
	  mMascotManager.Open(ref);
	}

	this->PostMessage(MOE_EXAMINE_QUIT_REQUESTED);
	break;
      }

    case MOE_POINT_AT:
      {
	// From the point_at tool (or hey, for testing): mark the point and
	// keep the chat bubble away from it
	BPoint point;
	if (msg->FindPoint("point", &point) == B_OK) {
	  moe_log("app", "pointer marker at %.0f,%.0f", point.x, point.y);
	  MoePointerMarker::Marker()->ShowAt(point);
	  MoeBubbleWindow* bubble = MoeBubbleWindow::WindowIfExists();
	  if (bubble != NULL)
	    bubble->SetAvoidPoint(point);
	}
	break;
      }

    case MOE_VOICE_TOGGLE:
      {
	// From a click on Moe, or from --listen: then the balloon goes
	// near the first mascot
	BMessage toggle(*msg);
	if (!toggle.HasRect("mascot_frame")
	    && mMascotManager.CountMascots() > 0)
	  toggle.AddRect("mascot_frame",
			 mMascotManager.MascotAt(0)->Frame());
	MoeVoiceController::Controller()->PostMessage(&toggle);
	break;
      }

    case MOE_VOICE_TRANSCRIPT:
      MoeBubbleWindow::Window()->PostMessage(msg);
      break;

    case MOE_LISTEN_LIGHT:
      for (int32 i = 0; i < mMascotManager.CountMascots(); i++)
	mMascotManager.MascotAt(i)->PostMessage(msg);
      break;

    case MOE_VOICE_CANCEL:
    case MOE_WAKE_RELOAD:
    case MOE_WAKE_RECORD:
      MoeVoiceController::Controller()->PostMessage(msg);
      break;

    case MOE_CHAT_BUBBLE_OPEN:
      {
	BRect mascotFrame;
	if (msg->FindRect("mascot_frame", &mascotFrame) == B_OK)
	  MoeBubbleWindow::Window()->ShowNear(mascotFrame);
	break;
      }

    case MOE_SETTINGS_OPEN:
      {
	BRect mascotFrame;
	MoeSettingsWindow* settingsWin = MoeSettingsWindow::Window();
	if (msg->FindRect("mascot_frame", &mascotFrame) == B_OK) {
	  settingsWin->ShowNear(mascotFrame);
	} else {
	  if (settingsWin->IsHidden())
	    settingsWin->Show();
	  settingsWin->Activate();
	}
	break;
      }

    case MOE_QUERY_MASCOTS:
      {
        BMessage reply(B_REPLY);
        for (int32 i = 0; i < mMascotManager.CountMascots(); i++) {
          entry_ref ref = mMascotManager.MascotAt(i)->Entry();
          reply.AddRef("refs", &ref);
        }
        msg->SendReply(&reply);
        break;
      }

    case MOE_MASCOT_ADD:
      {
        entry_ref srcRef;
        if (msg->FindRef("refs", &srcRef) != B_OK)
          break;

        BPath mascotsPath = MoeAppUtils::MascotsPath();
        create_directory(mascotsPath.Path(), 0755);

        BPath srcPath;
        BEntry srcEntry(&srcRef);
        srcEntry.GetPath(&srcPath);
        BPath dstPath(mascotsPath);
        dstPath.Append(srcRef.name);
        MoeAppUtils::CopyWithAttributes(srcPath.Path(), dstPath.Path());

        // Reply with success and the new entry_ref
        BMessage reply(B_REPLY);
        entry_ref newRef;
        get_ref_for_path(dstPath.Path(), &newRef);
        reply.AddRef("refs", &newRef);
        msg->SendReply(&reply);
        break;
      }

    case MOE_MASCOT_REMOVE:
      {
        entry_ref ref;
        if (msg->FindRef("refs", &ref) != B_OK)
          break;

        // Close mascot if it's open
        MoeMascot* existing = mMascotManager.FindByRef(ref);
        if (existing)
          mMascotManager.Close(existing);

        // Delete the file
        BEntry entry(&ref);
        if (entry.Exists())
          entry.Remove();

        this->PostMessage(MOE_EXAMINE_QUIT_REQUESTED);
        break;
      }

    case MOE_MASCOT_REOPEN_REQUESTED:
      {
	MoeMascot *mascot;

	msg->FindPointer("data", reinterpret_cast<void**>(&mascot));
	mMascotManager.Reopen(mascot);
	
	break;
      }

    case MOE_MASCOT_QUIT_REQUESTED:
      {
	MoeMascot *mascot;

	msg->FindPointer("data", reinterpret_cast<void**>(&mascot));
	mMascotManager.Close(mascot);
      }
      // PASS THROUGH
      
    case MOE_EXAMINE_QUIT_REQUESTED:
      {
	if (mMascotManager.CountMascots() == 0)
	  this->PostMessage(B_QUIT_REQUESTED);
	break;
      }
    }
}


int
main(int argc, char **argv)
{
  if (argc == 1)
    printf(sHelp);

  MoeApplication().Run();
}
