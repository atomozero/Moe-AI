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


#ifndef MOE_DEFS_H
#define MOE_DEFS_H


#define TRACKER_APP_SIGNATURE "application/x-vnd.Be-TRAK"
#define DESKBAR_APP_SIGNATURE "application/x-vnd.Be-TSKB"

#define MOE_APP_SIGNATURE "application/x-vnd.atomozero.Moe-AI"
#define MOE_CONFIG_DIRECTORY "/boot/home/config/settings/Moe-AI/"
#define MOE_CONFIG_FILE MOE_CONFIG_DIRECTORY "property"

#define MOE_MAX_SLICE_NUM 30

#define MOE_ATTR_SIZE      "MOE:SIZE"
#define MOE_ATTR_SIDE      "MOE:SIDE"
#define MOE_ATTR_X_RATE    "MOE:X_RATE"
#define MOE_ATTR_Y_RATE    "MOE:Y_RATE"
#define MOE_ATTR_X_LOCKED  "MOE:X_LOCKED"
#define MOE_ATTR_Y_LOCKED  "MOE:Y_LOCKED"
#define MOE_ATTR_PREF_APP  "MOE:PREF_APP"
#define MOE_ATTR_PREF_WIN  "MOE:PREF_WIN"
#define MOE_ATTR_ANIME     "MOE:ANIME:"

enum
{
  MOE_DUMMY_MESSAGE               = 'Mdmy',
  MOE_EXAMINE_QUIT_REQUESTED      = 'Meqr',
  MOE_MASCOT_QUIT_REQUESTED       = 'Mror',
  MOE_MASCOT_REOPEN_REQUESTED     = 'Mmqr',
  MOE_WINDOW_MODIFIED             = 'Mwmd',
  MOE_WINDOW_SHOW                 = 'Mwsw',
  MOE_WINDOW_REDRAW               = 'Mwrd',
  MOE_RATE_MODIFIED               = 'Mrmd',
  MOE_SET_SIZE                    = 'Mssz',
  MOE_SET_SIDE                    = 'Mssd',
  MOE_SET_PREF_APP                = 'Mspa',
  MOE_SET_PREF_APP_REQUESTED      = 'Mpar',
  MOE_SET_PREF_APP_WIN            = 'Mspw',
  MOE_SET_PREF_APP_WIN_REQUESTED  = 'Mpwr',
  MOE_LOCK_X                      = 'Mlcx',
  MOE_LOCK_Y                      = 'Mlcy',
  MOE_SET_POLLING_INTERVAL        = 'Mspi',
  MOE_SET_REDRAW_INTERVAL         = 'Msri',
  MOE_SET_WINK_INTERVAL           = 'Mswi',
  MOE_SET_DEBUG_FRAME_VISIBLE     = 'Msdf',
  MOE_ADD_IGNORE_APP              = 'Maia',
  MOE_ADD_IGNORE_APP_REQUESTED    = 'Mair',
  MOE_REMOVE_IGNORE_APP           = 'Mria',
  MOE_REMOVE_IGNORE_APP_REQUESTED = 'Mrir',
  MOE_WINK                        = 'Mwnk',
  MOE_WINK_DONE                   = 'Mwkd',

  MOE_CHAT_SEND                   = 'Mcsd',
  MOE_CHAT_RESPONSE               = 'Mcrs',
  MOE_CHAT_ERROR                  = 'Mcer',
  MOE_CHAT_CLEAR                  = 'Mccl',
  MOE_CHAT_TOOL_PROGRESS          = 'Mctp',
  MOE_CLAUDE_REQUEST              = 'Mcrq',
  MOE_CHAT_SET_API_KEY            = 'Mcak',
  MOE_CHAT_BUBBLE_OPEN            = 'Mcbo',
  MOE_SETTINGS_OPEN               = 'Msto',
  MOE_MASCOT_REPLACE              = 'Mmrp',
  MOE_MASCOT_TOGGLE               = 'Mmtg',
  MOE_SETTINGS_SAVE               = 'Mssv',
  MOE_BUBBLE_REPOSITION           = 'Mbrp',
  MOE_POINT_AT                    = 'Mpat',
  MOE_CHECK_BACKGROUND            = 'Mcbg',
  MOE_SLIDE_STEP                  = 'Msls',
  MOE_QUERY_MASCOTS               = 'Mqms',
  MOE_MASCOT_ADD                  = 'Mmad',
  MOE_MASCOT_REMOVE               = 'Mmrm',
  MOE_VOICE_TOGGLE                = 'Mvtg',
  MOE_VOICE_CLICK                 = 'Mvck',
  MOE_VOICE_HEARD                 = 'Mvhd',
  MOE_VOICE_ASK                   = 'Mvak',
  MOE_VOICE_PROGRESS              = 'Mvpg',
  MOE_VOICE_REPLY                 = 'Mvrp',
  MOE_VOICE_AUDIO                 = 'Mvau',
  MOE_VOICE_ERROR                 = 'Mver',
  MOE_VOICE_PLAYED                = 'Mvpd',
  MOE_VOICE_HIDE                  = 'Mvhi',
  // A double click: the first click started listening, drop it
  MOE_VOICE_CANCEL                = 'Mvcn',
  // To the chat bubble: "heard" and "text" of a voice exchange
  MOE_VOICE_TRANSCRIPT            = 'Mvtr',
  // To the chat bubble, when it is open: "text" of a voice status
  MOE_VOICE_STATUS                = 'Mvst',
  // Settings -> voice client: test the local server ("llm_url",
  // "model", "stt_url", "tts_url", "reply_to"); the reply has
  // "text" and "ok"
  MOE_LOCAL_TEST                  = 'Mltt',
  MOE_LOCAL_WARM                  = 'Mlwm',
  // Voice controller -> voice client: say "text" aloud ("reply_to" gets
  // MOE_VOICE_REPLY and MOE_VOICE_AUDIO, as for a question)
  MOE_VOICE_SAY                   = 'Mvsy',
  // Voice controller, every few seconds: is a reminder due?
  MOE_REMINDER_CHECK              = 'Mrck',
  // Voice controller -> app -> mascots: listening ("on") or not; the
  // light on the mascot's head pulses on its own timer
  MOE_LISTEN_LIGHT                = 'Mlli',
  MOE_LIGHT_TICK                  = 'Mltk',
  // Wake word: a burst of speech from the listener ("pcm"); settings
  // changed; recording started or stopped ("start", "reply_to"); one
  // recording's "features" for the record window; recordings saved
  MOE_WAKE_SEGMENT                = 'Mwsg',
  MOE_WAKE_RELOAD                 = 'Mwrl',
  MOE_WAKE_RECORD                 = 'Mwrc',
  MOE_WAKE_SAMPLE                 = 'Mwsm',
  MOE_WAKE_RECORDED               = 'Mwrd',
};


#define MOE_FASTEST_POLLING_INTERVAL 10000
#define MOE_DEFAULT_WINK_INTERVAL    3000000

#endif

