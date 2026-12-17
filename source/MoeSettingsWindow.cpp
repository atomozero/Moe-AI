// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Settings Window
//


#include <cstdio>
#include <cstring>
#include <AppFileInfo.h>
#include <Application.h>
#include <Alert.h>
#include <Bitmap.h>
#include <Box.h>
#include <Button.h>
#include <CheckBox.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <FilePanel.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <ListItem.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <NodeInfo.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <Roster.h>
#include <Screen.h>
#include <ScrollView.h>
#include <Size.h>
#include <StringView.h>
#include <StringList.h>
#include <TabView.h>
#include <GridView.h>
#include <GroupLayout.h>
#include <vector>
#include <GroupView.h>
#include <sys/stat.h>
#include <TextControl.h>
#include <TextView.h>
#include <TranslationUtils.h>
#include <Catalog.h>
#include <fs_attr.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"
#include "MoeAppUtils.h"
#include "MoeUtils.h"
#include "MoeProperty.h"
#include "MoeSettingsWindow.h"
#include "MoeClaudeClient.h"
#include "MoeGeminiClient.h"
#include "MoeWake.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "SettingsWindow"


static MoeSettingsWindow* sSettingsWindow = NULL;

// Message codes for internal use
enum {
  kMsgSaveAI         = 'SsAI',
  kMsgModelSelect    = 'SmSl',
  kMsgWinkSelect     = 'SwSl',
  kMsgPollSelect     = 'SpSl',
  kMsgDrawSelect     = 'SdSl',
  kMsgDebugToggle    = 'SdTg',
  kMsgActivityToggle = 'SaTg',
  kMsgSaveAssistant  = 'SsAs',
  kMsgAssistantSelect = 'SaSl',
  kMsgTestLocal      = 'StLc',
  kMsgWakeToggle     = 'SwkT',
  kMsgWakeRecord     = 'SwkR',
  kMsgMascotSelect   = 'SmcS',
  kMsgMascotActivate = 'SmcA',
  kMsgMascotAdd      = 'SmcD',
  kMsgMascotRemove   = 'SmcR',
  kMsgMascotAdded    = 'SmcE',
  kMsgMascotRefresh  = 'SmcF',
  kMsgTtsToggle      = 'StTg',
  kMsgVoiceSelect    = 'SvSl',
  kMsgSpeedSelect    = 'SsSl',
};

struct ModelInfo {
  const char* label;
  const char* id;
};

static const ModelInfo kModels[] = {
  { "Claude Sonnet 5.5", "claude-sonnet-5-5" },
  { "Claude Opus 5.5",   "claude-opus-5-5" },
  { "Claude Haiku 5.5",  "claude-haiku-5-5" },
};
static const int32 kModelCount = 3;

static const char* kSpeedLabels[] = {
  "Fastest", "Fast", "Slow", "Very Slow", "Slowest"
};


// ======== MoeMascotPreviewView ========

MoeMascotPreviewView::MoeMascotPreviewView(void)
  : BView("preview", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE)
  , fBitmap(NULL)
{
  SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
  SetExplicitMinSize(BSize(160, 160));
  SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED));
}


MoeMascotPreviewView::~MoeMascotPreviewView(void)
{
  delete fBitmap;
}


void
MoeMascotPreviewView::Draw(BRect updateRect)
{
  BRect bounds = Bounds();

  if (!fBitmap) {
    SetHighColor(ViewColor());
    FillRect(bounds);

    // Draw placeholder text
    SetHighColor(tint_color(ViewColor(), B_DARKEN_2_TINT));
    const char* text = B_TRANSLATE("No mascot selected");
    float textWidth = StringWidth(text);
    font_height fh;
    GetFontHeight(&fh);
    DrawString(text,
      BPoint((bounds.Width() - textWidth) / 2,
             bounds.Height() / 2 + fh.ascent / 2));
    return;
  }

  // Clear background
  SetHighColor(ViewColor());
  FillRect(bounds);

  // Use the content rect (visible area) for centering,
  // so the character appears centered even if it's not
  // centered in the source bitmap.
  float cw = fContentRect.Width() + 1;
  float ch = fContentRect.Height() + 1;
  float vw = bounds.Width() + 1;
  float vh = bounds.Height() + 1;

  float scale = std::min(vw / cw, vh / ch);
  // Don't scale up beyond 2x
  if (scale > 2.0f)
    scale = 2.0f;

  float dw = cw * scale;
  float dh = ch * scale;
  float dx = (vw - dw) / 2;
  float dy = (vh - dh) / 2;

  BRect destRect(dx, dy, dx + dw - 1, dy + dh - 1);

  SetDrawingMode(B_OP_ALPHA);
  SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
  DrawBitmap(fBitmap, fContentRect, destRect);
  SetDrawingMode(B_OP_COPY);
}


void
MoeMascotPreviewView::GetPreferredSize(float* width, float* height)
{
  *width = 160;
  *height = 160;
}


void
MoeMascotPreviewView::SetBitmap(BBitmap* bitmap)
{
  delete fBitmap;
  fBitmap = bitmap;
  if (fBitmap) {
    // Apply the same transparency processing used by the mascot
    // renderer, so BMP-style images with a solid background color
    // (e.g. green, white) have it converted to transparent in the
    // preview too.
    MoeUtils::TransparentLeftTop(fBitmap);
    fContentRect = _FindContentRect(fBitmap);
  }
  Invalidate();
}


BRect
MoeMascotPreviewView::_FindContentRect(BBitmap* bitmap)
{
  BRect bounds = bitmap->Bounds();
  int32 width = bounds.IntegerWidth() + 1;
  int32 height = bounds.IntegerHeight() + 1;
  int32 bpr = bitmap->BytesPerRow() / sizeof(rgb_color);
  const rgb_color* bits =
    reinterpret_cast<const rgb_color*>(bitmap->Bits());

  int32 minX = width, minY = height, maxX = -1, maxY = -1;

  for (int32 y = 0; y < height; y++)
    {
      for (int32 x = 0; x < width; x++)
	{
	  const rgb_color& pixel = bits[y * bpr + x];
	  if (pixel.alpha > 0)
	    {
	      if (x < minX) minX = x;
	      if (x > maxX) maxX = x;
	      if (y < minY) minY = y;
	      if (y > maxY) maxY = y;
	    }
	}
    }

  // If no visible content found, return full bounds
  if (maxX < 0)
    return bounds;

  return BRect(minX, minY, maxX, maxY);
}


// ======== MoeSettingsWindow ========

MoeSettingsWindow*
MoeSettingsWindow::Window(void)
{
  if (!sSettingsWindow)
    sSettingsWindow = new MoeSettingsWindow();
  return sSettingsWindow;
}


MoeSettingsWindow::MoeSettingsWindow(void)
  : BWindow(BRect(200, 200, 750, 650),
            B_TRANSLATE("Moe-AI Settings"),
            B_TITLED_WINDOW_LOOK,
            B_NORMAL_WINDOW_FEEL,
            B_AUTO_UPDATE_SIZE_LIMITS
            | B_CLOSE_ON_ESCAPE)
  , fAddPanel(NULL)
{
  BTabView* tabView = new BTabView("tabs", B_WIDTH_FROM_WIDEST);

  // === AI Tab ===
  BView* aiTab = new BView(B_TRANSLATE("AI"), B_WILL_DRAW);
  aiTab->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

  fApiKeyControl = new BTextControl(B_TRANSLATE("Claude API key:"), "",
                                    NULL);
  fApiKeyControl->TextView()->HideTyping(true);
  fApiKeyControl->SetExplicitMinSize(BSize(350, B_SIZE_UNSET));

  // Model popup
  BPopUpMenu* modelMenu = new BPopUpMenu("");
  for (int32 i = 0; i < kModelCount; i++) {
    BMessage* msg = new BMessage(kMsgModelSelect);
    msg->AddString("model", kModels[i].id);
    modelMenu->AddItem(new BMenuItem(kModels[i].label, msg));
  }
  fModelField = new BMenuField(B_TRANSLATE("Model:"), modelMenu);

  fPippoUrlControl = new BTextControl(B_TRANSLATE("MCP URL:"),
                                      "http://127.0.0.1:2607/mcp",
                                      NULL);

  fSystemPromptView = new BTextView("system_prompt");
  fSystemPromptView->SetWordWrap(true);
  BScrollView* promptScroll = new BScrollView("prompt_scroll",
                                              fSystemPromptView,
                                              B_WILL_DRAW | B_FRAME_EVENTS,
                                              false, true);

  BButton* saveAIButton = new BButton("save_ai",
                                      B_TRANSLATE("Save"),
                                      new BMessage(kMsgSaveAI));

  BLayoutBuilder::Group<>(aiTab, B_VERTICAL, 4)
    .SetInsets(B_USE_DEFAULT_SPACING)
    .Add(fApiKeyControl)
    .Add(fModelField)
    .Add(fPippoUrlControl)
    .Add(new BStringView("prompt_label",
                          B_TRANSLATE("System prompt:")))
    .Add(promptScroll, 5)
    .Add(saveAIButton)
  .End();

  tabView->AddTab(aiTab);

  // === Mascot Tab ===
  BView* mascotTab = new BView(B_TRANSLATE("Mascot"), B_WILL_DRAW);
  mascotTab->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

  // Mascot list view
  fMascotList = new BListView("mascot_list", B_SINGLE_SELECTION_LIST);
  fMascotList->SetSelectionMessage(new BMessage(kMsgMascotSelect));
  fMascotList->SetInvocationMessage(new BMessage(kMsgMascotActivate));
  fMascotListScroll = new BScrollView("mascot_list_scroll",
                                      fMascotList,
                                      B_WILL_DRAW | B_FRAME_EVENTS,
                                      false, true);

  // Preview
  fPreviewView = new MoeMascotPreviewView();

  // Buttons
  fActivateButton = new BButton("activate",
    B_TRANSLATE("Set active"),
    new BMessage(kMsgMascotActivate));
  fAddButton = new BButton("add",
    B_TRANSLATE("Add" B_UTF8_ELLIPSIS),
    new BMessage(kMsgMascotAdd));
  fRemoveButton = new BButton("remove",
    B_TRANSLATE("Remove"),
    new BMessage(kMsgMascotRemove));
  fRemoveButton->SetEnabled(false);

  // Wink popup
  BPopUpMenu* winkMenu = new BPopUpMenu("");
  for (int32 i = 0; i < 5; i++) {
    BMessage* msg = new BMessage(kMsgWinkSelect);
    bigtime_t interval = (i + 1) * 1000000;
    msg->AddInt64("interval", interval);
    BString label;
    label << (i + 1) << (i == 0 ? " second" : " seconds");
    winkMenu->AddItem(new BMenuItem(label.String(), msg));
  }
  fWinkField = new BMenuField(B_TRANSLATE("Wink:"), winkMenu);

  // Polling popup
  BPopUpMenu* pollMenu = new BPopUpMenu("");
  bigtime_t interval = MOE_FASTEST_POLLING_INTERVAL;
  for (int32 i = 0; i < 5; i++, interval *= 2) {
    BMessage* msg = new BMessage(kMsgPollSelect);
    msg->AddInt64("interval", interval);
    pollMenu->AddItem(new BMenuItem(kSpeedLabels[i], msg));
  }
  fPollingField = new BMenuField(B_TRANSLATE("Polling:"), pollMenu);

  // Redraw popup
  BPopUpMenu* drawMenu = new BPopUpMenu("");
  interval = MOE_FASTEST_POLLING_INTERVAL * 2;
  for (int32 i = 0; i < 5; i++, interval *= 2) {
    BMessage* msg = new BMessage(kMsgDrawSelect);
    msg->AddInt64("interval", interval);
    drawMenu->AddItem(new BMenuItem(kSpeedLabels[i], msg));
  }
  fRedrawField = new BMenuField(B_TRANSLATE("Redraw:"), drawMenu);

  fDebugFrameCheck = new BCheckBox("debug_frame",
                                   B_TRANSLATE("Debug frame visible"),
                                   new BMessage(kMsgDebugToggle));
  fActivityCheck = new BCheckBox("activity_window",
                                 B_TRANSLATE("Activity window (debug)"),
                                 new BMessage(kMsgActivityToggle));

  // Layout: top half is list + preview side by side, bottom is settings
  BLayoutBuilder::Group<>(mascotTab, B_VERTICAL, 4)
    .SetInsets(B_USE_DEFAULT_SPACING)
    .AddGroup(B_HORIZONTAL, 4, 3)
      .Add(fMascotListScroll, 2)
      .Add(fPreviewView, 3)
    .End()
    .AddGroup(B_HORIZONTAL, 4)
      .Add(fActivateButton)
      .Add(fAddButton)
      .Add(fRemoveButton)
      .AddGlue()
    .End()
    .AddGroup(B_HORIZONTAL, 8)
      .Add(fWinkField)
      .Add(fPollingField)
    .End()
    .AddGroup(B_HORIZONTAL, 8)
      .Add(fRedrawField)
      .AddGlue()
    .End()
    .AddGroup(B_HORIZONTAL, 8)
      .Add(fDebugFrameCheck)
      .Add(fActivityCheck)
      .AddGlue()
    .End()
  .End();

  tabView->AddTab(mascotTab);

  // === Voice Tab ===
  BView* voiceTab = new BView(B_TRANSLATE("Voice"), B_WILL_DRAW);
  voiceTab->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

  fTtsEnabledCheck = new BCheckBox("tts_enabled",
    B_TRANSLATE("Read responses aloud"),
    new BMessage(kMsgTtsToggle));

  // Voice selection
  BPopUpMenu* voiceMenu = new BPopUpMenu("");
  {
    BMessage* m1 = new BMessage(kMsgVoiceSelect);
    m1->AddString("voice", "espeak");
    voiceMenu->AddItem(new BMenuItem(
      B_TRANSLATE("espeak (fast, robotic)"), m1));

    BMessage* m2 = new BMessage(kMsgVoiceSelect);
    m2->AddString("voice", "it_IT-dii");
    voiceMenu->AddItem(new BMenuItem(
      B_TRANSLATE("Piper Female (natural, slow)"), m2));

    BMessage* m3 = new BMessage(kMsgVoiceSelect);
    m3->AddString("voice", "it_IT-miro");
    voiceMenu->AddItem(new BMenuItem(
      B_TRANSLATE("Piper Male (natural, slow)"), m3));
  }
  fVoiceField = new BMenuField(B_TRANSLATE("Voice:"), voiceMenu);

  // Speed
  BPopUpMenu* speedMenu = new BPopUpMenu("");
  {
    const struct { const char* label; const char* val; } speeds[] = {
      { "Slow",    "130" },
      { "Normal",  "160" },
      { "Fast",    "190" },
      { "Fastest", "220" },
    };
    for (int i = 0; i < 4; i++) {
      BMessage* sm = new BMessage(kMsgSpeedSelect);
      sm->AddString("speed", speeds[i].val);
      speedMenu->AddItem(new BMenuItem(speeds[i].label, sm));
    }
  }
  fSpeedField = new BMenuField(B_TRANSLATE("Speed:"), speedMenu);

  BLayoutBuilder::Group<>(voiceTab, B_VERTICAL, 4)
    .SetInsets(B_USE_DEFAULT_SPACING)
    .Add(fTtsEnabledCheck)
    .Add(fVoiceField)
    .Add(fSpeedField)
    .AddGlue()
    .Add(new BStringView("voice_info",
      B_TRANSLATE("Language is detected automatically.")))
  .End();

  tabView->AddTab(voiceTab);

  // === Voice assistant tab ===
  // Who answers a click on Moe: Gemini (audio and screenshot in one
  // request) or a server on the local network (OpenAI-compatible:
  // llama.cpp or Ollama, with speech-to-text and text-to-speech)
  BView* assistantTab = new BView(B_TRANSLATE("Assistant"), B_WILL_DRAW);
  assistantTab->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

  BPopUpMenu* assistantMenu = new BPopUpMenu("");
  {
    BMessage* gemini = new BMessage(kMsgAssistantSelect);
    gemini->AddString("backend", "gemini");
    assistantMenu->AddItem(new BMenuItem("Google Gemini", gemini));
    BMessage* local = new BMessage(kMsgAssistantSelect);
    local->AddString("backend", "local");
    assistantMenu->AddItem(new BMenuItem(
      B_TRANSLATE("Local server (llama.cpp, Ollama)"), local));
  }
  fAssistantField = new BMenuField(B_TRANSLATE("Assistant:"),
                                   assistantMenu);

  BPopUpMenu* actionsMenu = new BPopUpMenu("actions");
  {
    const char* labels[] = {
      B_TRANSLATE("Ask the first time"),
      B_TRANSLATE("Yes"),
      B_TRANSLATE("No, only show where to click")
    };
    const char* values[] = { "", "yes", "no" };
    for (int i = 0; i < 3; i++) {
      BMessage* message = new BMessage('SaAc');
      message->AddString("value", values[i]);
      actionsMenu->AddItem(new BMenuItem(labels[i], message));
    }
  }
  fActionsField = new BMenuField(B_TRANSLATE("Mouse and keyboard:"),
                                 actionsMenu);
  fActionsField->SetToolTip(B_TRANSLATE("Whether Moe may click, type "
    "and open applications for you when you ask by voice"));

  fGeminiKeyControl = new BTextControl(B_TRANSLATE("Gemini API key:"),
                                       "", NULL);
  fGeminiKeyControl->TextView()->HideTyping(true);
  fGeminiKeyControl->SetExplicitMinSize(BSize(350, B_SIZE_UNSET));
  fGeminiModelsControl = new BTextControl(B_TRANSLATE("Preferred models:"),
                                          "", NULL);
  fGeminiModelsControl->SetToolTip(B_TRANSLATE("Optional, separated by "
    "commas: tried before the built-in list"));

  BPopUpMenu* geminiVoiceMenu = new BPopUpMenu("");
  {
    static const char* kGeminiVoices[] = {
      "Kore", "Aoede", "Leda", "Zephyr", "Puck", "Charon", "Fenrir",
      "Orus", NULL
    };
    for (int32 i = 0; kGeminiVoices[i] != NULL; i++) {
      BMessage* m = new BMessage('none');
      m->AddString("voice", kGeminiVoices[i]);
      geminiVoiceMenu->AddItem(new BMenuItem(kGeminiVoices[i], m));
    }
  }
  fGeminiVoiceField = new BMenuField(B_TRANSLATE("Gemini voice:"),
                                     geminiVoiceMenu);

  fLocalLlmUrlControl = new BTextControl(B_TRANSLATE("Model server:"),
                                         "", NULL);
  fLocalLlmUrlControl->SetToolTip(B_TRANSLATE("OpenAI-compatible base "
    "URL, e.g. http://192.168.1.20:8080/v1 (llama.cpp) or "
    "http://192.168.1.20:11434/v1 (Ollama)"));
  fLocalLlmModelControl = new BTextControl(B_TRANSLATE("Vision model:"),
                                           "", NULL);
  fLocalLlmModelControl->SetToolTip(B_TRANSLATE("A model that sees "
    "images, for the questions that need the screenshot, e.g. qwen2.5vl "
    "or gemma3. Empty: Moe chooses (Ollama)"));
  fLocalTextModelControl = new BTextControl(B_TRANSLATE("Fast model:"),
                                            "", NULL);
  fLocalTextModelControl->SetToolTip(B_TRANSLATE("For the questions "
    "answered from the screen described in words, without a screenshot. "
    "Empty: the vision model, which then need not be loaded again"));
  fLocalSttUrlControl = new BTextControl(B_TRANSLATE("Speech to text:"),
                                         "", NULL);
  fLocalSttUrlControl->SetToolTip(B_TRANSLATE("Transcription endpoint, "
    "e.g. http://192.168.1.20:8081/v1/audio/transcriptions "
    "(whisper.cpp)"));
  fLocalTtsUrlControl = new BTextControl(B_TRANSLATE("Text to speech:"),
                                         "", NULL);
  fLocalTtsUrlControl->SetToolTip(B_TRANSLATE("Speech endpoint, e.g. "
    "http://192.168.1.20:8082/v1/audio/speech"));
  fLocalTtsVoiceControl = new BTextControl(B_TRANSLATE("Voice:"), "",
                                           NULL);

  fWaitControl = new BTextControl(B_TRANSLATE("Wait for an answer (s):"),
                                  "", NULL);
  fWaitControl->SetToolTip(B_TRANSLATE("How long to wait for a model "
    "before trying the next one, or giving up"));

  BButton* saveAssistantButton = new BButton("save_assistant",
    B_TRANSLATE("Save"), new BMessage(kMsgSaveAssistant));

  BBox* geminiBox = fGeminiBox = new BBox("gemini_box");
  fGeminiHidden = false;
  geminiBox->SetLabel("Google Gemini");
  BGridView* geminiGroup = new BGridView(B_USE_SMALL_SPACING, 4);
  BLayoutBuilder::Grid<>(geminiGroup)
    .SetInsets(B_USE_SMALL_SPACING)
    .AddTextControl(fGeminiKeyControl, 0, 0)
    .AddTextControl(fGeminiModelsControl, 0, 1)
    .AddMenuField(fGeminiVoiceField, 0, 2)
    .Add(new BStringView("gemini_info", B_TRANSLATE("Free key: "
      "aistudio.google.com/apikey")), 1, 3)
  .End();
  geminiBox->AddChild(geminiGroup);

  BBox* localBox = fLocalBox = new BBox("local_box");
  fLocalHidden = false;
  localBox->SetLabel(B_TRANSLATE("Local server"));
  BGridView* localGroup = new BGridView(B_USE_SMALL_SPACING, 4);
  BLayoutBuilder::Grid<>(localGroup)
    .SetInsets(B_USE_SMALL_SPACING)
    .AddTextControl(fLocalLlmUrlControl, 0, 0)
    .AddTextControl(fLocalLlmModelControl, 0, 1)
    .AddTextControl(fLocalTextModelControl, 0, 2)
    .AddTextControl(fLocalSttUrlControl, 0, 3)
    .AddTextControl(fLocalTtsUrlControl, 0, 4)
    .AddTextControl(fLocalTtsVoiceControl, 0, 5)
    .Add(fTestLocalButton = new BButton("test_local",
      B_TRANSLATE("Test connection"), new BMessage(kMsgTestLocal)), 1, 6)
  .End();
  localBox->AddChild(localGroup);

  BBox* wakeBox = new BBox("wake_box");
  wakeBox->SetLabel(B_TRANSLATE("Wake word"));
  fWakeCheck = new BCheckBox("wake", B_TRANSLATE("Call Moe by saying "
    "\"Hey Moe\", without a click"), new BMessage(kMsgWakeToggle));
  fWakeCheck->SetToolTip(B_TRANSLATE("The microphone stays on; what it "
    "hears is checked on this computer and sent nowhere, until you call "
    "Moe"));
  fWakeStatus = new BStringView("wake_status", "");
  BGroupView* wakeGroup = new BGroupView(B_VERTICAL, 4);
  BLayoutBuilder::Group<>(wakeGroup)
    .SetInsets(B_USE_SMALL_SPACING)
    .Add(fWakeCheck)
    .AddGroup(B_HORIZONTAL)
      .Add(fWakeStatus)
      .AddGlue()
      .Add(new BButton("wake_record", B_TRANSLATE("Record..."),
                       new BMessage(kMsgWakeRecord)))
    .End()
  .End();
  wakeBox->AddChild(wakeGroup);

  BLayoutBuilder::Group<>(assistantTab, B_VERTICAL, 6)
    .SetInsets(B_USE_DEFAULT_SPACING)
    .Add(fAssistantField)
    .Add(geminiBox)
    .Add(localBox)
    .Add(fWaitControl)
    .AddGlue()
    .AddGroup(B_HORIZONTAL)
      .AddGlue()
      .Add(saveAssistantButton)
    .End()
  .End();

  tabView->AddTab(assistantTab);

  // In the Voice tab, after the speech settings
  if (BGroupLayout* voiceLayout
      = dynamic_cast<BGroupLayout*>(voiceTab->GetLayout())) {
    voiceLayout->AddView(3, fActionsField);
    voiceLayout->AddView(4, wakeBox);
  }

  // === Window layout ===
  BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
    .Add(tabView)
  .End();

  // Set minimum window size
  SetSizeLimits(450, 1000, 400, 800);
  ResizeTo(550, 500);
  CenterOnScreen();

  _LoadSettings();
  _PopulateMascotList();
}


MoeSettingsWindow::~MoeSettingsWindow(void)
{
  sSettingsWindow = NULL;
  delete fAddPanel;

  // Clean up entry_ref list
  for (int32 i = 0; i < fMascotRefs.CountItems(); i++)
    delete reinterpret_cast<entry_ref*>(fMascotRefs.ItemAt(i));
}


BPath
MoeSettingsWindow::_MascotsPath(void)
{
  return MoeAppUtils::MascotsPath();
}


void
MoeSettingsWindow::_PopulateMascotList(void)
{
  // This function modifies BViews (BListView, preview, buttons)
  // and MUST be called from the window's own thread only.
  // Use PostMessage(kMsgMascotRefresh) from other threads.

  // Clear existing
  while (fMascotList->CountItems() > 0) {
    BListItem* item = fMascotList->RemoveItem((int32)0);
    delete item;
  }
  for (int32 i = 0; i < fMascotRefs.CountItems(); i++)
    delete reinterpret_cast<entry_ref*>(fMascotRefs.ItemAt(i));
  fMascotRefs.MakeEmpty();

  // Query active mascots from MoeApplication
  BMessage query(MOE_QUERY_MASCOTS);
  BMessage reply;
  BList activeRefs;

  BMessenger appMessenger(be_app);
  if (appMessenger.SendMessage(&query, &reply, 1000000, 1000000) == B_OK) {
    entry_ref ref;
    for (int32 i = 0; reply.FindRef("refs", i, &ref) == B_OK; i++)
      activeRefs.AddItem(new entry_ref(ref));
  }

  // Scan mascots/ directory
  BPath mascotsPath = _MascotsPath();
  BDirectory dir(mascotsPath.Path());

  if (dir.InitCheck() == B_OK) {
    BEntry entry;
    while (dir.GetNextEntry(&entry) == B_OK) {
      BPath filePath;
      entry.GetPath(&filePath);
      BString name(filePath.Leaf());

      // Only show image files
      if (name.FindLast(".png") < 0 && name.FindLast(".jpg") < 0
          && name.FindLast(".bmp") < 0 && name.FindLast(".gif") < 0)
        continue;

      entry_ref ref;
      entry.GetRef(&ref);

      // Check if this mascot is active
      bool isActive = false;
      for (int32 j = 0; j < activeRefs.CountItems(); j++) {
        entry_ref* activeRef = reinterpret_cast<entry_ref*>(activeRefs.ItemAt(j));
        if (*activeRef == ref) {
          isActive = true;
          break;
        }
      }

      // Build display name with active indicator
      BString displayName;
      if (isActive)
        displayName << B_UTF8_BULLET " ";
      // Strip extension for display
      int32 dotPos = name.FindLast('.');
      if (dotPos > 0)
        name.Truncate(dotPos);
      // Capitalize first letter
      if (name.Length() > 0) {
        char first = name.ByteAt(0);
        if (first >= 'a' && first <= 'z')
          name.SetByteAt(0, first - 'a' + 'A');
      }
      displayName << name;

      fMascotList->AddItem(new BStringItem(displayName.String()));
      fMascotRefs.AddItem(new entry_ref(ref));
    }
  }

  // Clean up active refs
  for (int32 i = 0; i < activeRefs.CountItems(); i++)
    delete reinterpret_cast<entry_ref*>(activeRefs.ItemAt(i));

  // Select first item if any
  if (fMascotList->CountItems() > 0) {
    fMascotList->Select(0);
    _UpdatePreview(0);
  }
}


void
MoeSettingsWindow::_UpdatePreview(int32 index)
{
  if (index < 0 || index >= fMascotRefs.CountItems()) {
    fPreviewView->SetBitmap(NULL);
    fRemoveButton->SetEnabled(false);
    return;
  }

  entry_ref* ref = reinterpret_cast<entry_ref*>(fMascotRefs.ItemAt(index));
  BBitmap* bitmap = BTranslationUtils::GetBitmap(ref);
  fPreviewView->SetBitmap(bitmap);
  fRemoveButton->SetEnabled(true);
}


void
MoeSettingsWindow::ShowNear(BRect mascotFrame)
{
  BRect screen = BScreen().Frame();
  BRect frame = Frame();
  float w = frame.Width();
  float h = frame.Height();

  float mascotCX = mascotFrame.left + mascotFrame.Width() / 2;

  float x, y;

  float spaceRight = screen.right - mascotFrame.right;
  float spaceLeft = mascotFrame.left - screen.left;

  if (spaceRight >= w + 10)
    x = mascotFrame.right + 10;
  else if (spaceLeft >= w + 10)
    x = mascotFrame.left - w - 10;
  else
    x = mascotCX - w / 2;

  y = mascotFrame.top;

  if (x < screen.left + 5) x = screen.left + 5;
  if (x + w > screen.right - 5) x = screen.right - w - 5;
  if (y < screen.top + 5) y = screen.top + 5;
  if (y + h > screen.bottom - 5) y = screen.bottom - h - 5;

  MoveTo(x, y);

  if (IsHidden())
    Show();
  Activate();

  // Post a message to refresh the mascot list on the window's own
  // thread. This is critical: _PopulateMascotList() modifies BViews
  // and must run on the window thread, not the application thread.
  PostMessage(kMsgMascotRefresh);
}


static BString
_ReadConfigString(const char* filename, const char* defaultVal)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << filename;
  BFile file(path.String(), B_READ_ONLY);
  if (file.InitCheck() != B_OK)
    return BString(defaultVal);

  off_t size;
  file.GetSize(&size);
  if (size <= 0 || size > 4096)
    return BString(defaultVal);

  BString result;
  char* buf = result.LockBuffer(size + 1);
  file.Read(buf, size);
  buf[size] = '\0';
  result.UnlockBuffer(size);
  result.Trim();

  if (result.Length() == 0)
    return BString(defaultVal);
  return result;
}


void
MoeSettingsWindow::_LoadSettings(void)
{
  // Load API key
  BString path(MOE_CONFIG_DIRECTORY);
  path << "claude_api_key";
  BFile file(path.String(), B_READ_ONLY);
  if (file.InitCheck() == B_OK) {
    off_t size;
    file.GetSize(&size);
    if (size > 0 && size < 256) {
      char buf[257];
      file.Read(buf, size);
      buf[size] = '\0';
      BString key(buf);
      key.Trim();
      fApiKeyControl->SetText(key.String());
    }
  }

  // Load model
  path.SetTo(MOE_CONFIG_DIRECTORY);
  path << "claude_model";
  BFile modelFile(path.String(), B_READ_ONLY);
  BString currentModel("claude-sonnet-5-5");
  if (modelFile.InitCheck() == B_OK) {
    off_t size;
    modelFile.GetSize(&size);
    if (size > 0 && size < 128) {
      char buf[129];
      modelFile.Read(buf, size);
      buf[size] = '\0';
      currentModel.SetTo(buf);
      currentModel.Trim();
    }
  }
  BMenu* modelMenu = fModelField->Menu();
  for (int32 i = 0; i < kModelCount; i++) {
    BMenuItem* item = modelMenu->ItemAt(i);
    if (item)
      item->SetMarked(currentModel == kModels[i].id);
  }

  // Load Pippo URL
  path.SetTo(MOE_CONFIG_DIRECTORY);
  path << "pippo_url";
  BFile urlFile(path.String(), B_READ_ONLY);
  if (urlFile.InitCheck() == B_OK) {
    off_t size;
    urlFile.GetSize(&size);
    if (size > 0 && size < 512) {
      char buf[513];
      urlFile.Read(buf, size);
      buf[size] = '\0';
      BString url(buf);
      url.Trim();
      fPippoUrlControl->SetText(url.String());
    }
  }

  // Load system prompt
  path.SetTo(MOE_CONFIG_DIRECTORY);
  path << "system_prompt";
  BFile promptFile(path.String(), B_READ_ONLY);
  if (promptFile.InitCheck() == B_OK) {
    off_t size;
    promptFile.GetSize(&size);
    if (size > 0 && size < 4096) {
      char* buf = new char[size + 1];
      promptFile.Read(buf, size);
      buf[size] = '\0';
      fSystemPromptView->SetText(buf);
      delete[] buf;
    }
  }

  // Load mascot settings from MoeProperty
  MoeProperty* property = MoeProperty::Property();

  // Mark wink interval
  bigtime_t winkInterval = property->GetWinkInterval();
  BMenu* winkMenu = fWinkField->Menu();
  for (int32 i = 0; i < 5; i++) {
    bigtime_t val = (i + 1) * 1000000;
    BMenuItem* item = winkMenu->ItemAt(i);
    if (item)
      item->SetMarked(winkInterval == val);
  }

  // Mark polling interval
  bigtime_t pollInterval = property->GetPollingInterval();
  BMenu* pollMenu = fPollingField->Menu();
  bigtime_t pval = MOE_FASTEST_POLLING_INTERVAL;
  for (int32 i = 0; i < 5; i++, pval *= 2) {
    BMenuItem* item = pollMenu->ItemAt(i);
    if (item)
      item->SetMarked(pollInterval == pval);
  }

  // Mark redraw interval
  bigtime_t drawInterval = property->GetRedrawInterval();
  BMenu* drawMenu = fRedrawField->Menu();
  bigtime_t dval = MOE_FASTEST_POLLING_INTERVAL * 2;
  for (int32 i = 0; i < 5; i++, dval *= 2) {
    BMenuItem* item = drawMenu->ItemAt(i);
    if (item)
      item->SetMarked(drawInterval == dval);
  }

  // Debug frame
  fDebugFrameCheck->SetValue(property->IsDebugFrameVisible() ? 1 : 0);
  fActivityCheck->SetValue(MoeDebugLog::IsWindowEnabled() ? 1 : 0);

  // Load TTS settings
  BString ttsEnabled = _ReadConfigString("tts_enabled", "0");
  fTtsEnabledCheck->SetValue(ttsEnabled == "1" ? 1 : 0);

  BString voice = _ReadConfigString("tts_voice", "espeak");
  BMenu* vMenu = fVoiceField->Menu();
  for (int32 i = 0; i < vMenu->CountItems(); i++) {
    BMenuItem* item = vMenu->ItemAt(i);
    if (item) {
      const char* v;
      if (item->Message()->FindString("voice", &v) == B_OK)
        item->SetMarked(voice == v);
    }
  }

  // Voice assistant
  BString backend = _ReadConfigString("voice_backend", "gemini");
  backend.Trim();
  BMenu* aMenu = fAssistantField->Menu();
  for (int32 i = 0; i < aMenu->CountItems(); i++) {
    const char* b;
    if (aMenu->ItemAt(i)->Message()->FindString("backend", &b) == B_OK)
      aMenu->ItemAt(i)->SetMarked(backend == b
                                  || (i == 0 && backend != "local"));
  }
  _UpdateWakeStatus();
  BString actions = _ReadConfigString("voice_actions", "");
  actions.Trim();
  BMenu* acMenu = fActionsField->Menu();
  for (int32 i = 0; i < acMenu->CountItems(); i++) {
    const char* v;
    if (acMenu->ItemAt(i)->Message()->FindString("value", &v) == B_OK)
      acMenu->ItemAt(i)->SetMarked(actions == v
        || (i == 0 && actions != "yes" && actions != "no"));
  }
  BString geminiKey = _ReadConfigString("gemini_api_key", "");
  geminiKey.Trim();
  fGeminiKeyControl->SetText(geminiKey.String());
  BString models = _ReadConfigString("gemini_model", "");
  models.Trim();
  models.ReplaceAll("\n", ", ");
  fGeminiModelsControl->SetText(models.String());
  BString geminiVoice = _ReadConfigString("gemini_voice", "Kore");
  geminiVoice.Trim();
  BMenu* gvMenu = fGeminiVoiceField->Menu();
  for (int32 i = 0; i < gvMenu->CountItems(); i++)
    gvMenu->ItemAt(i)->SetMarked(geminiVoice == gvMenu->ItemAt(i)->Label());
  const struct { BTextControl* control; const char* file;
                 const char* fallback; } localFields[] = {
    { fLocalLlmUrlControl, "local_llm_url", "" },
    { fLocalLlmModelControl, "local_llm_model", "" },
    { fLocalTextModelControl, "local_text_model", "" },
    { fLocalSttUrlControl, "local_stt_url", "" },
    { fLocalTtsUrlControl, "local_tts_url", "" },
    { fLocalTtsVoiceControl, "local_tts_voice", "" },
    { fWaitControl, "voice_wait", "12" },
  };
  for (size_t i = 0; i < sizeof(localFields) / sizeof(localFields[0]);
       i++) {
    BString value = _ReadConfigString(localFields[i].file,
                                      localFields[i].fallback);
    value.Trim();
    localFields[i].control->SetText(value.String());
  }
  _UpdateAssistantFields();

  BString speed = _ReadConfigString("tts_speed", "160");
  BMenu* sMenu = fSpeedField->Menu();
  for (int32 i = 0; i < sMenu->CountItems(); i++) {
    BMenuItem* item = sMenu->ItemAt(i);
    if (item) {
      const char* s;
      if (item->Message()->FindString("speed", &s) == B_OK)
        item->SetMarked(speed == s);
    }
  }
}


static void
_WriteConfigFile(const char* filename, const char* content)
{
  BString path(MOE_CONFIG_DIRECTORY);
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  path << filename;
  BFile file(path.String(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
  if (file.InitCheck() == B_OK)
    file.Write(content, strlen(content));
}


// A settings file only its owner can read: it holds an API key
static void
_WritePrivateConfigFile(const char* filename, const char* content)
{
  _WriteConfigFile(filename, content);
  BString path(MOE_CONFIG_DIRECTORY);
  path << filename;
  chmod(path.String(), 0600);
}


void
MoeSettingsWindow::_SaveAISettings(void)
{
  _WritePrivateConfigFile("claude_api_key", fApiKeyControl->Text());

  BMenuItem* modelItem = fModelField->Menu()->FindMarked();
  if (modelItem) {
    BMessage* msg = modelItem->Message();
    const char* model;
    if (msg && msg->FindString("model", &model) == B_OK)
      _WriteConfigFile("claude_model", model);
  }

  _WriteConfigFile("pippo_url", fPippoUrlControl->Text());

  const char* prompt = fSystemPromptView->Text();
  if (prompt && prompt[0] != '\0')
    _WriteConfigFile("system_prompt", prompt);

  MoeClaudeClient::Client()->ReloadSettings();
}


void
MoeSettingsWindow::_UpdateAssistantFields(void)
{
  BMenuItem* item = fAssistantField->Menu()->FindMarked();
  const char* backend = "gemini";
  if (item != NULL)
    item->Message()->FindString("backend", &backend);
  bool local = strcmp(backend, "local") == 0;
  fGeminiKeyControl->SetEnabled(!local);
  fGeminiModelsControl->SetEnabled(!local);
  fGeminiVoiceField->SetEnabled(!local);
  fLocalLlmUrlControl->SetEnabled(local);
  fLocalLlmModelControl->SetEnabled(local);
  fLocalTextModelControl->SetEnabled(local);
  fLocalSttUrlControl->SetEnabled(local);
  fLocalTtsUrlControl->SetEnabled(local);
  fLocalTtsVoiceControl->SetEnabled(local);
  fTestLocalButton->SetEnabled(local);

  if (local != fGeminiHidden) {
    if (local)
      fGeminiBox->Hide();
    else
      fGeminiBox->Show();
    fGeminiHidden = local;
  }
  if (local == fLocalHidden) {
    if (local)
      fLocalBox->Show();
    else
      fLocalBox->Hide();
    fLocalHidden = !local;
  }
}


void
MoeSettingsWindow::_SaveAssistantSettings(void)
{
  BMenuItem* item = fAssistantField->Menu()->FindMarked();
  const char* backend = "gemini";
  if (item != NULL)
    item->Message()->FindString("backend", &backend);
  _WriteConfigFile("voice_backend", backend);

  BMenuItem* actionsItem = fActionsField->Menu()->FindMarked();
  const char* actions = "";
  if (actionsItem != NULL)
    actionsItem->Message()->FindString("value", &actions);
  _WriteConfigFile("voice_actions", actions);

  BString key(fGeminiKeyControl->Text());
  key.Trim();
  _WritePrivateConfigFile("gemini_api_key", key.String());

  // One model per line in the file
  BStringList models;
  BString(fGeminiModelsControl->Text()).Split(",", true, models);
  BString modelLines;
  for (int32 i = 0; i < models.CountStrings(); i++) {
    BString model(models.StringAt(i));
    model.Trim();
    if (model.Length() > 0)
      modelLines << model << "\n";
  }
  _WriteConfigFile("gemini_model", modelLines.String());

  BMenuItem* voice = fGeminiVoiceField->Menu()->FindMarked();
  if (voice != NULL)
    _WriteConfigFile("gemini_voice", voice->Label());

  const struct { BTextControl* control; const char* file; } fields[] = {
    { fLocalLlmUrlControl, "local_llm_url" },
    { fLocalLlmModelControl, "local_llm_model" },
    { fLocalTextModelControl, "local_text_model" },
    { fLocalSttUrlControl, "local_stt_url" },
    { fLocalTtsUrlControl, "local_tts_url" },
    { fLocalTtsVoiceControl, "local_tts_voice" },
  };
  for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
    BString value(fields[i].control->Text());
    value.Trim();
    _WriteConfigFile(fields[i].file, value.String());
  }

  int wait = atoi(fWaitControl->Text());
  if (wait < 3 || wait > 300)
    wait = 12;
  BString waitText;
  waitText << wait;
  fWaitControl->SetText(waitText.String());
  _WriteConfigFile("voice_wait", waitText.String());
  moe_log("settings", "voice assistant: %s", backend);
}


void
MoeSettingsWindow::_SaveMascotSettings(void)
{
  MoeProperty* property = MoeProperty::Property();

  BMenuItem* winkItem = fWinkField->Menu()->FindMarked();
  if (winkItem) {
    bigtime_t interval;
    if (winkItem->Message()->FindInt64("interval", &interval) == B_OK) {
      BMessage msg(MOE_SET_WINK_INTERVAL);
      msg.AddInt64("data", interval);
      property->PostMessage(&msg);
    }
  }

  BMenuItem* pollItem = fPollingField->Menu()->FindMarked();
  if (pollItem) {
    bigtime_t interval;
    if (pollItem->Message()->FindInt64("interval", &interval) == B_OK) {
      BMessage msg(MOE_SET_POLLING_INTERVAL);
      msg.AddInt64("data", interval);
      property->PostMessage(&msg);
    }
  }

  BMenuItem* drawItem = fRedrawField->Menu()->FindMarked();
  if (drawItem) {
    bigtime_t interval;
    if (drawItem->Message()->FindInt64("interval", &interval) == B_OK) {
      BMessage msg(MOE_SET_REDRAW_INTERVAL);
      msg.AddInt64("data", interval);
      property->PostMessage(&msg);
    }
  }

  bool debugVisible = fDebugFrameCheck->Value() != 0;
  BMessage dbgMsg(MOE_SET_DEBUG_FRAME_VISIBLE);
  dbgMsg.AddBool("data", debugVisible);
  property->PostMessage(&dbgMsg);
}


void
MoeSettingsWindow::MessageReceived(BMessage* msg)
{
  switch (msg->what) {
    case kMsgSaveAI:
      _SaveAISettings();
      break;

    case kMsgModelSelect:
      break;

    case kMsgMascotRefresh:
      _PopulateMascotList();
      break;

    case kMsgMascotSelect:
    {
      int32 index = fMascotList->CurrentSelection();
      _UpdatePreview(index);
      break;
    }

    case kMsgMascotActivate:
    {
      int32 index = fMascotList->CurrentSelection();
      if (index < 0 || index >= fMascotRefs.CountItems())
        break;

      entry_ref* ref = reinterpret_cast<entry_ref*>(fMascotRefs.ItemAt(index));
      BMessage toggleMsg(MOE_MASCOT_REPLACE);
      toggleMsg.AddRef("refs", ref);
      be_app->PostMessage(&toggleMsg);

      // Refresh the list after a short delay to show updated active state
      BMessage refreshMsg(kMsgMascotSelect);
      BMessenger(this).SendMessage(&refreshMsg);
      // Re-populate to update active indicators
      _PopulateMascotList();
      break;
    }

    case kMsgMascotAdd:
    {
      if (!fAddPanel) {
        BMessage* panelMsg = new BMessage(kMsgMascotAdded);
        fAddPanel = new BFilePanel(B_OPEN_PANEL,
          new BMessenger(this), NULL,
          B_FILE_NODE, false, panelMsg, NULL, true, true);
        fAddPanel->Window()->SetTitle(
          B_TRANSLATE("Choose mascot image to add"));
      }
      fAddPanel->SetPanelDirectory("/boot/home");
      fAddPanel->Show();
      break;
    }

    case kMsgMascotAdded:
    {
      // File selected from panel - copy to mascots/ directory
      entry_ref srcRef;
      if (msg->FindRef("refs", &srcRef) != B_OK)
        break;

      BMessage addMsg(MOE_MASCOT_ADD);
      addMsg.AddRef("refs", &srcRef);
      BMessage reply;
      BMessenger(be_app).SendMessage(&addMsg, &reply, 2000000, 2000000);

      // Refresh list
      _PopulateMascotList();
      break;
    }

    case kMsgMascotRemove:
    {
      int32 index = fMascotList->CurrentSelection();
      if (index < 0 || index >= fMascotRefs.CountItems())
        break;

      entry_ref* ref = reinterpret_cast<entry_ref*>(fMascotRefs.ItemAt(index));
      BString text(B_TRANSLATE("Remove mascot \"%name%\" from the collection?"));
      text.ReplaceAll("%name%", ref->name);

      BAlert* alert = new BAlert(
        B_TRANSLATE("Remove mascot"),
        text.String(),
        B_TRANSLATE("Remove"),
        B_TRANSLATE("Cancel"),
        NULL,
        B_WIDTH_AS_USUAL,
        B_WARNING_ALERT);
      alert->SetShortcut(1, B_ESCAPE);

      if (alert->Go() == 0) {
        BMessage removeMsg(MOE_MASCOT_REMOVE);
        removeMsg.AddRef("refs", ref);
        be_app->PostMessage(&removeMsg);

        // Refresh list
        _PopulateMascotList();
      }
      break;
    }

    case kMsgWinkSelect:
    {
      bigtime_t interval;
      if (msg->FindInt64("interval", &interval) == B_OK) {
        BMessage wmsg(MOE_SET_WINK_INTERVAL);
        wmsg.AddInt64("data", interval);
        MoeProperty::Property()->PostMessage(&wmsg);
      }
      break;
    }

    case kMsgPollSelect:
    {
      bigtime_t interval;
      if (msg->FindInt64("interval", &interval) == B_OK) {
        BMessage pmsg(MOE_SET_POLLING_INTERVAL);
        pmsg.AddInt64("data", interval);
        MoeProperty::Property()->PostMessage(&pmsg);
      }
      break;
    }

    case kMsgDrawSelect:
    {
      bigtime_t interval;
      if (msg->FindInt64("interval", &interval) == B_OK) {
        BMessage dmsg(MOE_SET_REDRAW_INTERVAL);
        dmsg.AddInt64("data", interval);
        MoeProperty::Property()->PostMessage(&dmsg);
      }
      break;
    }

    case kMsgDebugToggle:
    {
      bool visible = fDebugFrameCheck->Value() != 0;
      BMessage dbgMsg(MOE_SET_DEBUG_FRAME_VISIBLE);
      dbgMsg.AddBool("data", visible);
      MoeProperty::Property()->PostMessage(&dbgMsg);
      break;
    }

    case kMsgActivityToggle:
      MoeDebugLog::SetWindowEnabled(fActivityCheck->Value() != 0);
      break;

    case kMsgAssistantSelect:
      _UpdateAssistantFields();
      break;

    case kMsgSaveAssistant:
      _SaveAssistantSettings();
      break;

    case 'SaAc':
    {
      const char* value = "";
      msg->FindString("value", &value);
      _WriteConfigFile("voice_actions", value);
      break;
    }

    case kMsgWakeToggle:
    {
      std::vector<MoeWake::Features> recordings;
      float threshold;
      if (fWakeCheck->Value() == B_CONTROL_ON
          && !MoeWake::Load(recordings, &threshold)) {
        // Nothing recorded yet: that first
        fWakeCheck->SetValue(B_CONTROL_OFF);
        (new MoeWakeRecordWindow(BMessenger(this)))->Show();
        break;
      }
      MoeWake::SetEnabled(fWakeCheck->Value() == B_CONTROL_ON);
      be_app->PostMessage(MOE_WAKE_RELOAD);
      break;
    }

    case kMsgWakeRecord:
      (new MoeWakeRecordWindow(BMessenger(this)))->Show();
      break;

    case MOE_WAKE_RECORDED:
      _UpdateWakeStatus();
      break;

    case kMsgTestLocal:
    {
      // With what is in the fields now, saved or not
      BMessage test(MOE_LOCAL_TEST);
      test.AddString("llm_url", fLocalLlmUrlControl->Text());
      test.AddString("model", fLocalLlmModelControl->Text());
      test.AddString("stt_url", fLocalSttUrlControl->Text());
      test.AddString("tts_url", fLocalTtsUrlControl->Text());
      test.AddMessenger("reply_to", BMessenger(this));
      MoeGeminiClient::Client()->PostMessage(&test);
      fTestLocalButton->SetEnabled(false);
      fTestLocalButton->SetLabel(B_TRANSLATE("Testing..."));
      break;
    }

    case MOE_LOCAL_TEST:
    {
      fTestLocalButton->SetLabel(B_TRANSLATE("Test connection"));
      _UpdateAssistantFields();
      bool ok = msg->GetBool("ok", false);
      BAlert* alert = new BAlert(B_TRANSLATE("Local server"),
        msg->GetString("text", ""), B_TRANSLATE("OK"), NULL, NULL,
        B_WIDTH_AS_USUAL, ok ? B_INFO_ALERT : B_WARNING_ALERT);
      alert->SetFlags(alert->Flags() | B_CLOSE_ON_ESCAPE);
      alert->Go(NULL);
      break;
    }

    case kMsgTtsToggle:
      _WriteConfigFile("tts_enabled",
        fTtsEnabledCheck->Value() ? "1" : "0");
      break;

    case kMsgVoiceSelect:
    {
      const char* voice;
      if (msg->FindString("voice", &voice) == B_OK)
        _WriteConfigFile("tts_voice", voice);
      break;
    }

    case kMsgSpeedSelect:
    {
      const char* speed;
      if (msg->FindString("speed", &speed) == B_OK)
        _WriteConfigFile("tts_speed", speed);
      break;
    }

    default:
      BWindow::MessageReceived(msg);
      break;
  }
}


bool
MoeSettingsWindow::QuitRequested(void)
{
  _SaveMascotSettings();
  Hide();
  return false;
}


void
MoeSettingsWindow::_UpdateWakeStatus(void)
{
  std::vector<MoeWake::Features> recordings;
  float threshold;
  bool recorded = MoeWake::Load(recordings, &threshold);
  fWakeCheck->SetValue(recorded && MoeWake::IsEnabled()
                       ? B_CONTROL_ON : B_CONTROL_OFF);
  fWakeStatus->SetText(recorded ? B_TRANSLATE("Recorded")
                                : B_TRANSLATE("Not recorded yet"));
}
