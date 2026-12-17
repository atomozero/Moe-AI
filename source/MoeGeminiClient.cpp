// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Gemini API client for voice questions
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <Catalog.h>
#include <DataIO.h>
#include <File.h>
#include <HttpFields.h>
#include <HttpRequest.h>
#include <HttpResult.h>
#include <HttpSession.h>
#include <List.h>
#include <OS.h>
#include <Url.h>
#include "MoeDefs.h"
#include "MoeActiveWindowWatcher.h"
#include "MoeAudio.h"
#include "MoeGuideTools.h"
#include "MoeJsonHelper.h"
#include "MoeGeminiClient.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "GeminiClient"

using namespace BPrivate::Network;


static const char* kApiBase =
  "https://generativelanguage.googleapis.com/v1beta/models/";
// Each model has its own free daily quota: when one runs out, the next
// one is used
static const char* kDefaultModels[] = {
  "gemini-3.8-flash", "gemini-3.7-flash", "gemini-3.5-flash", NULL
};
static const char* kTtsModel = "gemini-3.8-flash-tts";
static const char* kDefaultVoice = "Kore";
static const int32 kMaxSteps = 5;
static const size_t kMaxQuestions = 6;

static const char* kVoicePrompt =
  "You are Moe, a cute and friendly desktop mascot living on Haiku OS "
  "(RenkuOS), and a guide for its user. The user talks to you by voice; "
  "each question comes with a screenshot of the screen as it is now. "
  "Your answer is read aloud: answer in the user's language, in one or "
  "two short sentences, without markdown, lists or emoji. "
  "To show where something is, call point_at with pixel coordinates in "
  "the most recent screenshot, and give your spoken answer in the same "
  "reply. Use the other tools only when the screenshot is not enough. "
  "You cannot click, type or change anything: guide the user one step "
  "at a time. Begin your answer with what the user said, transcribed "
  "between \xc2\xab and \xc2\xbb, then your answer.";


static MoeGeminiClient* sClient = NULL;


// #pragma mark - JSON helpers


// i is just after the opening quote; returns the index after the
// closing one
static int32
_SkipString(const BString& json, int32 i)
{
  for (; i < json.Length(); i++) {
    if (json[i] == '\\')
      i++;
    else if (json[i] == '"')
      return i + 1;
  }
  return json.Length();
}


// Returns the index just after the value that starts at i
static int32
_SkipValue(const BString& json, int32 i)
{
  int32 depth = 0;
  for (; i < json.Length(); i++) {
    char c = json[i];
    if (c == '"') {
      i = _SkipString(json, i + 1) - 1;
      if (depth == 0)
        return i + 1;
    } else if (c == '{' || c == '[') {
      depth++;
    } else if (c == '}' || c == ']') {
      if (depth == 0)
        return i;
      if (--depth == 0)
        return i + 1;
    } else if (depth == 0 && c == ',') {
      return i;
    }
  }
  return json.Length();
}


// The raw value of a key of this object itself, not of a nested one
static BString
_Member(const BString& obj, const char* key)
{
  int32 i = obj.FindFirst('{');
  if (i < 0)
    return BString();
  i++;
  size_t keyLength = strlen(key);
  while (i < obj.Length()) {
    while (i < obj.Length() && obj[i] != '"' && obj[i] != '}')
      i++;
    if (i >= obj.Length() || obj[i] == '}')
      break;
    int32 keyStart = i + 1;
    int32 keyEnd = _SkipString(obj, keyStart);
    bool match = keyEnd - 1 - keyStart == (int32)keyLength
      && strncmp(obj.String() + keyStart, key, keyLength) == 0;
    i = keyEnd;
    while (i < obj.Length() && (obj[i] == ' ' || obj[i] == ':'
           || obj[i] == '\n' || obj[i] == '\r' || obj[i] == '\t'))
      i++;
    int32 end = _SkipValue(obj, i);
    if (match) {
      BString value;
      obj.CopyInto(value, i, end - i);
      value.Trim();
      return value;
    }
    i = end;
    while (i < obj.Length() && obj[i] != ',' && obj[i] != '}')
      i++;
    if (i < obj.Length() && obj[i] == ',')
      i++;
  }
  return BString();
}


static BString
_MemberString(const BString& obj, const char* key)
{
  BString raw = _Member(obj, key);
  if (raw.Length() == 0 || raw[0] != '"')
    return BString();
  BString wrapper("{\"v\":");
  wrapper << raw << "}";
  return MoeJsonHelper::FindString(wrapper, "v");
}


// The items of a JSON array, without its brackets
static BString
_ArrayItems(const BString& array)
{
  BString items(array);
  items.Trim();
  if (items.Length() >= 2 && items[0] == '[')
    items.Truncate(items.Length() - 1).Remove(0, 1);
  return items;
}


static BString
_ReadSetting(const char* name)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << name;
  BFile file(path.String(), B_READ_ONLY);
  BString value;
  off_t size;
  if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK
      || size <= 0 || size > 4096)
    return value;
  char* buffer = value.LockBuffer(size + 1);
  ssize_t bytes = file.Read(buffer, size);
  value.UnlockBuffer(bytes > 0 ? bytes : 0);
  value.Trim();
  return value;
}


static BString
_ApiError(const BString& response, int32 status)
{
  BString error;
  if (status == 429)
    return B_TRANSLATE("Gemini quota used up for today.");
  if (status == 0)
    return B_TRANSLATE("Could not reach Gemini. "
                       "Check the internet connection.");

  BString message = _MemberString(_Member(response, "error"), "message");
  error.SetToFormat("Gemini: HTTP %" B_PRId32, status);
  if (message.Length() > 0) {
    int32 dot = message.FindFirst(". ");
    if (dot > 0 && dot < 160)
      message.Truncate(dot + 1);
    error << " - " << message;
  }
  return error;
}


static void
_SendError(BMessenger& replyTo, const char* text)
{
  BMessage error(MOE_VOICE_ERROR);
  error.AddString("error", text);
  replyTo.SendMessage(&error);
}


// #pragma mark - MoeGeminiClient


MoeGeminiClient*
MoeGeminiClient::Client(void)
{
  if (sClient == NULL) {
    sClient = new MoeGeminiClient();
    sClient->Run();
  }
  return sClient;
}


bool
MoeGeminiClient::HasApiKey(void)
{
  return _ReadSetting("gemini_api_key").Length() > 0;
}


MoeGeminiClient::MoeGeminiClient(void)
  : BLooper("MoeGeminiClient"),
    fHttpSession(new BHttpSession()),
    fGuide(new MoeGuideTools()),
    fModelIndex(0),
    fShotCount(0)
{
}


MoeGeminiClient::~MoeGeminiClient(void)
{
  delete fGuide;
  delete fHttpSession;
}


void
MoeGeminiClient::_LoadSettings(void)
{
  fApiKey = _ReadSetting("gemini_api_key");
  fApiKey.RemoveSet(" \t\r\n");

  // gemini_model: models to use, one per line, before the defaults
  BStringList models, lines;
  _ReadSetting("gemini_model").Split("\n", true, lines);
  for (int32 i = 0; i < lines.CountStrings(); i++) {
    BString model(lines.StringAt(i));
    model.Trim();
    if (model.Length() > 0 && !models.HasString(model))
      models.Add(model);
  }
  for (int32 i = 0; kDefaultModels[i] != NULL; i++) {
    if (!models.HasString(kDefaultModels[i]))
      models.Add(kDefaultModels[i]);
  }
  if (models != fModels) {
    fModels = models;
    fModelIndex = 0;
    fHistory.clear();
  }

  fVoice = _ReadSetting("gemini_voice");
  if (fVoice.Length() == 0)
    fVoice = kDefaultVoice;
}


void
MoeGeminiClient::MessageReceived(BMessage* msg)
{
  switch (msg->what) {
    case MOE_VOICE_ASK:
    {
      const void* pcm;
      ssize_t size;
      BMessenger replyTo;
      if (msg->FindData("pcm", B_RAW_TYPE, &pcm, &size) != B_OK
          || msg->FindMessenger("reply_to", &replyTo) != B_OK)
        break;
      _Ask(pcm, size, replyTo);
      break;
    }

    case MOE_CHAT_CLEAR:
      fHistory.clear();
      break;

    default:
      BLooper::MessageReceived(msg);
      break;
  }
}


BString
MoeGeminiClient::_Tools(void)
{
  // MCP tool objects are {"name","description","inputSchema"}; Gemini
  // takes the same with the schema as parametersJsonSchema
  const BStringList& tools = fGuide->Tools();
  BString result("[{\"functionDeclarations\":[");
  for (int32 i = 0; i < tools.CountStrings(); i++) {
    BString tool(tools.StringAt(i));
    tool.ReplaceAll("\"inputSchema\"", "\"parametersJsonSchema\"");
    result << tool << ",";
  }
  result << "{\"name\":\"" << MoeGuideTools::kPointAtName
         << "\",\"description\":\""
         << MoeJsonHelper::Escape(MoeGuideTools::kPointAtDescription)
         << "\",\"parametersJsonSchema\":" << MoeGuideTools::kPointAtSchema
         << "}]}]";
  return result;
}


// History and the current question as Gemini contents; turns of the
// same role in a row are merged into one
BString
MoeGeminiClient::_Contents(const std::vector<Turn>& current)
{
  std::vector<const Turn*> turns;
  for (size_t q = 0; q < fHistory.size(); q++) {
    for (size_t t = 0; t < fHistory[q].size(); t++)
      turns.push_back(&fHistory[q][t]);
  }
  for (size_t t = 0; t < current.size(); t++)
    turns.push_back(&current[t]);

  BString contents("[");
  for (size_t i = 0; i < turns.size(); i++) {
    if (i > 0 && turns[i - 1]->model == turns[i]->model)
      contents << ",";
    else {
      if (i > 0)
        contents << "]},";
      contents << "{\"role\":\"" << (turns[i]->model ? "model" : "user")
               << "\",\"parts\":[";
    }
    contents << turns[i]->parts;
  }
  if (turns.size() > 0)
    contents << "]}";
  contents << "]";
  return contents;
}


BString
MoeGeminiClient::_Post(const char* model, const BString& body,
                       int32* status)
{
  *status = 0;
  try {
    BString url(kApiBase);
    url << model << ":generateContent";
    BHttpRequest request(BUrl(url.String(), true));
    request.SetMethod(BHttpMethod(BHttpMethod::Post));
    request.SetTimeout(90000000);

    BHttpFields fields;
    fields.AddField("x-goog-api-key", fApiKey.String());
    fields.AddField("content-type", "application/json");
    request.SetFields(fields);

    auto data = std::make_unique<BMallocIO>();
    data->Write(body.String(), body.Length());
    data->Seek(0, SEEK_SET);
    request.SetRequestBody(std::move(data), "application/json",
                           body.Length());

    BHttpResult result = fHttpSession->Execute(std::move(request));
    BHttpBody& httpBody = result.Body();
    BString response;
    if (httpBody.text.has_value())
      response = httpBody.text.value();
    *status = result.Status().code;
    return response;
  } catch (...) {
    fprintf(stderr, "Gemini: request failed\n");
    return BString();
  }
}


void
MoeGeminiClient::_Ask(const void* pcm, size_t size, BMessenger replyTo)
{
  _LoadSettings();
  if (fApiKey.Length() == 0) {
    _SendError(replyTo, B_TRANSLATE("No Gemini API key: save it in "
      "~/config/settings/Moe-AI/gemini_api_key"));
    return;
  }

  // What the user is looking at
  BString context;
  MoeActiveWindowWatcher* watcher = MoeActiveWindowWatcher::Watcher();
  watcher->Lock();
  if (watcher->IsActive()) {
    context << "[The user is currently using: "
            << watcher->CurrentAppName()
            << " (window: " << watcher->CurrentWin() << ")]";
  }
  watcher->Unlock();

  // The screen goes with the question, which saves a round trip
  bool isError;
  BString shot = fGuide->Call("screenshot", "{\"max_size\":1024}",
                              &isError);
  BString imageData, imageType, shotInfo;
  if (!isError) {
    BStringList blocks;
    MoeJsonHelper::SplitObjects(MoeJsonHelper::FindArray(shot, "content"),
                                blocks);
    for (int32 i = 0; i < blocks.CountStrings(); i++) {
      BString type = _MemberString(blocks.StringAt(i), "type");
      if (type == "image") {
        imageData = _Member(blocks.StringAt(i), "data");   // quoted
        imageType = _MemberString(blocks.StringAt(i), "mimeType");
      } else if (type == "text") {
        shotInfo = _MemberString(blocks.StringAt(i), "text");
      }
    }
  }
  shot = "";

  BString audio;
  {
    BMallocIO wav;
    moe_make_wav((const int16*)pcm, size / 2, MoeVoiceRecorder::kRate, 1,
                 wav);
    moe_base64_encode(wav.Buffer(), wav.BufferLength(), audio);
  }

  BString note(context);
  if (imageData.Length() > 0)
    note << "\n[Screenshot of the screen now: " << shotInfo << "]";
  else
    note << "\n[No screenshot available]";

  Turn question;
  question.model = false;
  question.parts << "{\"inlineData\":{\"mimeType\":\"audio/wav\",\"data\":\""
                 << audio << "\"}},{\"text\":\""
                 << MoeJsonHelper::Escape(note.String()) << "\"}";
  if (imageData.Length() > 0)
    question.parts << ",{\"inlineData\":{\"mimeType\":\"" << imageType
                   << "\",\"data\":" << imageData << "}}";
  audio = "";
  imageData = "";

  // current: this question as sent; kept: what stays in the history
  // once it is answered, without audio or images (the transcript is
  // added when the answer arrives)
  std::vector<Turn> current, kept;
  current.push_back(question);
  kept.push_back(Turn());
  kept[0].model = false;

  BString systemInstruction("{\"parts\":[{\"text\":\"");
  systemInstruction << MoeJsonHelper::Escape(kVoicePrompt) << "\"}]}";
  BString tools = _Tools();

  BString answer;
  int32 retries = 0;
  for (int32 step = 0; step < kMaxSteps;) {
    if (fModelIndex >= fModels.CountStrings())
      fModelIndex = 0;
    BString model = fModels.StringAt(fModelIndex);

    BString body("{\"systemInstruction\":");
    body << systemInstruction << ",\"contents\":" << _Contents(current)
         << ",\"tools\":" << tools
         << ",\"generationConfig\":{\"maxOutputTokens\":4096,"
            "\"thinkingConfig\":{\"thinkingLevel\":\"LOW\"}}}";

    int32 status;
    bigtime_t start = system_time();
    BString response = _Post(model.String(), body, &status);
    fprintf(stderr, "Gemini %s step %" B_PRId32 ": HTTP %" B_PRId32
            " in %.1f s\n", model.String(), step, status,
            (system_time() - start) / 1000000.0);

    if (status == 429 && fModelIndex + 1 < fModels.CountStrings()) {
      // Daily quota of this model used up: the next model, and a new
      // conversation (thought signatures belong to the model that wrote
      // them)
      fModelIndex++;
      fHistory.clear();
      current.resize(1);
      kept.resize(1);
      continue;
    }
    if ((status == 0 || status == 500 || status == 503) && retries < 2) {
      retries++;
      snooze(2000000 * retries);
      continue;
    }
    if (status != 200) {
      _SendError(replyTo, _ApiError(response, status).String());
      return;
    }
    step++;

    BStringList candidates;
    MoeJsonHelper::SplitObjects(_Member(response, "candidates"),
                                candidates);
    BString content = candidates.CountStrings() > 0
      ? _Member(candidates.StringAt(0), "content") : BString();
    BString partsArray = _Member(content, "parts");
    if (partsArray.Length() == 0) {
      BString reason = candidates.CountStrings() > 0
        ? _MemberString(candidates.StringAt(0), "finishReason")
        : _MemberString(_Member(response, "promptFeedback"), "blockReason");
      BString text(B_TRANSLATE("Gemini gave no answer"));
      if (reason.Length() > 0)
        text << " (" << reason << ")";
      _SendError(replyTo, text.String());
      return;
    }

    // The model turn goes back exactly as it came (thought signatures)
    Turn modelTurn;
    modelTurn.model = true;
    modelTurn.parts = _ArrayItems(partsArray);
    current.push_back(modelTurn);
    kept.push_back(modelTurn);

    BStringList parts;
    MoeJsonHelper::SplitObjects(partsArray, parts);
    Turn results, keptResults;
    results.model = keptResults.model = false;
    BString text;
    for (int32 i = 0; i < parts.CountStrings(); i++) {
      const BString& part = parts.StringAt(i);
      BString call = _Member(part, "functionCall");
      if (call.Length() == 0) {
        if (_Member(part, "thought") != "true")
          text << _MemberString(part, "text");
        continue;
      }

      BString name = _MemberString(call, "name");
      BString id = _MemberString(call, "id");
      BString args = _Member(call, "args");
      if (args.Length() == 0)
        args = "{}";

      BMessage progress(MOE_VOICE_PROGRESS);
      progress.AddString("tool", name);
      replyTo.SendMessage(&progress);

      bool failed;
      BString result = fGuide->Call(name.String(), args, &failed);

      // MCP content -> functionResponse: the text joined, images as
      // parts of the response
      BString resultText, images;
      BStringList blocks;
      MoeJsonHelper::SplitObjects(MoeJsonHelper::FindArray(result,
                                                            "content"),
                                  blocks);
      for (int32 b = 0; b < blocks.CountStrings(); b++) {
        const BString& block = blocks.StringAt(b);
        BString type = _MemberString(block, "type");
        if (type == "text") {
          if (resultText.Length() > 0)
            resultText << "\n";
          resultText << _MemberString(block, "text");
        } else if (type == "image") {
          BString shotName;
          shotName.SetToFormat("shot%" B_PRId32 ".png", ++fShotCount);
          if (images.Length() > 0)
            images << ",";
          images << "{\"inlineData\":{\"mimeType\":\""
                 << _MemberString(block, "mimeType") << "\",\"data\":"
                 << _Member(block, "data") << ",\"displayName\":\""
                 << shotName << "\"}}";
          resultText << "\n[image: " << shotName << "]";
        }
      }

      BString head("{\"functionResponse\":{");
      if (id.Length() > 0)
        head << "\"id\":\"" << MoeJsonHelper::Escape(id.String()) << "\",";
      head << "\"name\":\"" << MoeJsonHelper::Escape(name.String())
           << "\",\"response\":{\"" << (failed ? "error" : "result")
           << "\":\"";
      BString full(head), light(head);
      full << MoeJsonHelper::Escape(resultText.String()) << "\"}";
      if (images.Length() > 0)
        full << ",\"parts\":[" << images << "]";
      full << "}}";
      BString lightText(resultText);
      if (images.Length() > 0)
        lightText << " (image not kept)";
      light << MoeJsonHelper::Escape(lightText.String()) << "\"}}}";

      if (results.parts.Length() > 0) {
        results.parts << ",";
        keptResults.parts << ",";
      }
      results.parts << full;
      keptResults.parts << light;
    }

    if (results.parts.Length() > 0) {
      current.push_back(results);
      kept.push_back(keptResults);
    }

    // An answer, possibly together with point_at: done, no need to send
    // the tool results back first
    text.Trim();
    if (text.Length() > 0) {
      answer = text;
      break;
    }
    if (results.parts.Length() == 0) {
      _SendError(replyTo, B_TRANSLATE("Gemini gave no answer"));
      return;
    }
  }

  if (answer.Length() == 0) {
    _SendError(replyTo, B_TRANSLATE("Moe got lost looking at the screen. "
                                    "Try asking again."));
    return;
  }

  // «what the user said» answer
  BString heard;
  if (answer.StartsWith("\xc2\xab")) {
    int32 close = answer.FindFirst("\xc2\xbb");
    if (close > 0) {
      answer.CopyInto(heard, 2, close - 2);
      answer.Remove(0, close + 2);
      answer.Trim();
      heard.Trim();
    }
  }

  BString keptQuestion(context);
  keptQuestion << "\n[Voice question; audio and screenshot not kept] "
               << (heard.Length() > 0 ? heard.String() : "(not transcribed)");
  kept[0].parts << "{\"text\":\""
                << MoeJsonHelper::Escape(keptQuestion.String()) << "\"}";
  fHistory.push_back(kept);
  while (fHistory.size() > kMaxQuestions)
    fHistory.erase(fHistory.begin());

  BMessage reply(MOE_VOICE_REPLY);
  reply.AddString("text", answer);
  reply.AddString("heard", heard);
  replyTo.SendMessage(&reply);

  _Speak(answer, replyTo);
}


void
MoeGeminiClient::_Speak(const BString& text, BMessenger replyTo)
{
  BMessage audio(MOE_VOICE_AUDIO);
  if (text.Length() == 0) {
    replyTo.SendMessage(&audio);
    return;
  }

  BString prompt("Say in a cheerful, warm, friendly voice:\n");
  prompt << text;
  BString body("{\"contents\":[{\"role\":\"user\",\"parts\":[{\"text\":\"");
  body << MoeJsonHelper::Escape(prompt.String())
       << "\"}]}],\"generationConfig\":{\"responseModalities\":[\"AUDIO\"],"
          "\"speechConfig\":{\"voiceConfig\":{\"prebuiltVoiceConfig\":"
          "{\"voiceName\":\"" << MoeJsonHelper::Escape(fVoice.String())
       << "\"}}}}}";

  int32 status = 0;
  BString response;
  for (int32 attempt = 0; attempt < 2; attempt++) {
    bigtime_t start = system_time();
    response = _Post(kTtsModel, body, &status);
    fprintf(stderr, "Gemini TTS: HTTP %" B_PRId32 " in %.1f s\n", status,
            (system_time() - start) / 1000000.0);
    if (status != 500 && status != 503)
      break;
    snooze(1500000);
  }

  // The audio is a long base64 string: find it and decode it where it
  // is rather than copying it through the JSON helpers
  int32 inlineData = response.FindFirst("\"inlineData\"");
  int32 key = inlineData >= 0 ? response.FindFirst("\"data\"", inlineData)
                              : -1;
  int32 open = key >= 0 ? response.FindFirst('"', key + 6) : -1;
  int32 close = open >= 0 ? response.FindFirst('"', open + 1) : -1;
  BMallocIO data;
  if (status == 200 && close > open
      && moe_base64_decode(response.String() + open + 1, close - open - 1,
                           data)) {
    // "mimeType" comes before or after "data"
    BString mime = MoeJsonHelper::FindString(
      BString(response.String() + inlineData, key - inlineData), "mimeType");
    if (mime.Length() == 0)
      mime = MoeJsonHelper::FindString(
        BString(response.String() + close, 200), "mimeType");
    if (mime.StartsWith("audio/L16") || mime.StartsWith("audio/pcm")) {
      // Raw samples: wrap them in a WAV header
      uint32 rate = 24000;
      int32 r = mime.FindFirst("rate=");
      if (r >= 0)
        rate = atoi(mime.String() + r + 5);
      BMallocIO wav;
      moe_make_wav((const int16*)data.Buffer(), data.BufferLength() / 2,
                   rate, 1, wav);
      audio.AddData("wav", B_RAW_TYPE, wav.Buffer(), wav.BufferLength());
    } else {
      audio.AddData("wav", B_RAW_TYPE, data.Buffer(), data.BufferLength());
    }
  } else {
    fprintf(stderr, "Gemini TTS failed: %s\n",
            _ApiError(response, status).String());
  }
  replyTo.SendMessage(&audio);
}
