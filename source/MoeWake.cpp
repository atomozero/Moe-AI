//
//  'Moe' window sitter for BeOS.
//  Wake word: "Hey Moe" instead of a click
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <Application.h>
#include <Autolock.h>
#include <Directory.h>
#include <Entry.h>
#include <String.h>
#include <Button.h>
#include <Catalog.h>
#include <File.h>
#include <FindDirectory.h>
#include <LayoutBuilder.h>
#include <MediaRecorder.h>
#include <MediaRoster.h>
#include <StringView.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"
#include "MoeWake.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Wake"


static const int32 kRate = 16000;
static const int32 kFrameSamples = kRate / 100;        // 10 ms
static const int32 kWarmupSamples = kRate / 4;
static const int32 kRingSamples = kRate * 3;
static const int32 kFloorFrames = 30;                 // to learn the room
static const int32 kStartFrames = 3;                  // loud, to begin
static const int32 kEndFrames = 20;                   // quiet, to end
static const int32 kPreRollFrames = 15;
static const int32 kMinBurst = kRate * 3 / 10;        // 0.3 s
static const int32 kMaxBurst = kRate * 18 / 10;       // 1.8 s
static const char* kTemplatesFile = "wake_templates";
static const char* kEnabledFile = "wake_enabled";
static const char* kHistoryFile = "wake_history";
static const off_t kHistoryMax = 200 * 1024;


// #pragma mark - Features


static const int kFftSize = 512;
static const int kWindow = 400;                       // 25 ms
static const int kHop = 160;                          // 10 ms
static const int kMelBands = 26;

struct MelBand {
  int first;
  std::vector<float> weights;
};

static float sHamming[kWindow];
static std::vector<MelBand> sBands;
static float sDct[MoeWake::kCoefficients][kMelBands];
static bool sTablesReady = false;


static double
_Mel(double hz)
{
  return 2595.0 * log10(1.0 + hz / 700.0);
}


static double
_Hz(double mel)
{
  return 700.0 * (pow(10.0, mel / 2595.0) - 1.0);
}


static void
_MakeTables(void)
{
  if (sTablesReady)
    return;
  for (int i = 0; i < kWindow; i++)
    sHamming[i] = 0.54 - 0.46 * cos(2 * M_PI * i / (kWindow - 1));

  // Triangular bands, even on the mel scale, from 100 Hz to 7 kHz
  double low = _Mel(100), high = _Mel(7000);
  int bins[kMelBands + 2];
  for (int i = 0; i < kMelBands + 2; i++) {
    double hz = _Hz(low + (high - low) * i / (kMelBands + 1));
    bins[i] = (int)floor((kFftSize + 1) * hz / kRate);
  }
  sBands.resize(kMelBands);
  for (int b = 0; b < kMelBands; b++) {
    int left = bins[b], center = bins[b + 1], right = bins[b + 2];
    if (center <= left)
      center = left + 1;
    if (right <= center)
      right = center + 1;
    sBands[b].first = left;
    sBands[b].weights.clear();
    for (int k = left; k < right; k++)
      sBands[b].weights.push_back(k < center
        ? (float)(k - left) / (center - left)
        : (float)(right - k) / (right - center));
  }

  for (int c = 0; c < MoeWake::kCoefficients; c++) {
    for (int b = 0; b < kMelBands; b++)
      sDct[c][b] = cos(M_PI * (c + 1) * (b + 0.5) / kMelBands);
  }
  sTablesReady = true;
}


// In place, radix 2
static void
_Fft(float* re, float* im, int n)
{
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j) {
      std::swap(re[i], re[j]);
      std::swap(im[i], im[j]);
    }
  }
  for (int length = 2; length <= n; length <<= 1) {
    double angle = -2 * M_PI / length;
    float wr = cos(angle), wi = sin(angle);
    for (int i = 0; i < n; i += length) {
      float cr = 1, ci = 0;
      for (int k = 0; k < length / 2; k++) {
        int a = i + k, b = a + length / 2;
        float tr = re[b] * cr - im[b] * ci;
        float ti = re[b] * ci + im[b] * cr;
        re[b] = re[a] - tr;
        im[b] = im[a] - ti;
        re[a] += tr;
        im[a] += ti;
        float next = cr * wr - ci * wi;
        ci = cr * wi + ci * wr;
        cr = next;
      }
    }
  }
}


void
MoeWake::Extract(const int16* pcm, size_t count, Features& out)
{
  _MakeTables();
  out.clear();
  if (count < (size_t)kWindow)
    return;

  // Pre-emphasis
  std::vector<float> x(count);
  float last = 0;
  for (size_t i = 0; i < count; i++) {
    float s = pcm[i] / 32768.0f;
    x[i] = s - 0.97f * last;
    last = s;
  }

  int frames = 1 + (count - kWindow) / kHop;
  out.resize(frames * kCoefficients);
  float re[kFftSize], im[kFftSize], power[kFftSize / 2 + 1];
  float bands[kMelBands];
  for (int f = 0; f < frames; f++) {
    const float* frame = &x[f * kHop];
    for (int i = 0; i < kFftSize; i++) {
      re[i] = i < kWindow ? frame[i] * sHamming[i] : 0;
      im[i] = 0;
    }
    _Fft(re, im, kFftSize);
    for (int k = 0; k <= kFftSize / 2; k++)
      power[k] = re[k] * re[k] + im[k] * im[k];
    for (int b = 0; b < kMelBands; b++) {
      float sum = 0;
      for (size_t w = 0; w < sBands[b].weights.size(); w++) {
        int k = sBands[b].first + w;
        if (k <= kFftSize / 2)
          sum += power[k] * sBands[b].weights[w];
      }
      bands[b] = log(std::max(sum, 1e-10f));
    }
    for (int c = 0; c < kCoefficients; c++) {
      float sum = 0;
      for (int b = 0; b < kMelBands; b++)
        sum += sDct[c][b] * bands[b];
      out[f * kCoefficients + c] = sum;
    }
  }

  // The microphone and the room out: each coefficient around zero
  for (int c = 0; c < kCoefficients; c++) {
    float mean = 0;
    for (int f = 0; f < frames; f++)
      mean += out[f * kCoefficients + c];
    mean /= frames;
    for (int f = 0; f < frames; f++)
      out[f * kCoefficients + c] -= mean;
  }
}


// Dynamic time warping, per step of the path
float
MoeWake::Distance(const Features& a, const Features& b)
{
  int na = a.size() / kCoefficients, nb = b.size() / kCoefficients;
  if (na == 0 || nb == 0)
    return 1e9;
  if (na > nb * 5 / 2 || nb > na * 5 / 2)
    return 1e9;                               // far too long or short

  std::vector<float> previous(nb), current(nb);
  for (int i = 0; i < na; i++) {
    for (int j = 0; j < nb; j++) {
      float d = 0;
      for (int c = 0; c < kCoefficients; c++) {
        float diff = a[i * kCoefficients + c] - b[j * kCoefficients + c];
        d += diff * diff;
      }
      d = sqrtf(d);
      float best;
      if (i == 0 && j == 0)
        best = 0;
      else if (i == 0)
        best = current[j - 1];
      else if (j == 0)
        best = previous[j];
      else
        best = std::min(previous[j - 1], std::min(previous[j],
                                                  current[j - 1]));
      current[j] = d + best;
    }
    std::swap(previous, current);
  }
  return previous[nb - 1] / (na + nb);
}


float
MoeWake::Threshold(const std::vector<Features>& recordings)
{
  float worst = 0;
  for (size_t i = 0; i < recordings.size(); i++) {
    for (size_t j = i + 1; j < recordings.size(); j++)
      worst = std::max(worst, Distance(recordings[i], recordings[j]));
  }
  // A little more than the recordings differ among themselves
  return worst * 1.4f;
}


static BString
_ConfigPath(const char* name)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << name;
  return path;
}


bool
MoeWake::Load(std::vector<Features>& recordings, float* threshold)
{
  recordings.clear();
  BFile file(_ConfigPath(kTemplatesFile).String(), B_READ_ONLY);
  char magic[4];
  int32 version, count;
  if (file.InitCheck() != B_OK || file.Read(magic, 4) != 4
      || memcmp(magic, "MOEW", 4) != 0
      || file.Read(&version, 4) != 4 || version != 1
      || file.Read(threshold, 4) != 4 || file.Read(&count, 4) != 4
      || count < 1 || count > 16)
    return false;
  for (int32 i = 0; i < count; i++) {
    int32 frames;
    if (file.Read(&frames, 4) != 4 || frames < 1 || frames > 1000)
      return false;
    Features features(frames * kCoefficients);
    ssize_t bytes = features.size() * sizeof(float);
    if (file.Read(features.data(), bytes) != bytes)
      return false;
    recordings.push_back(features);
  }
  return true;
}


bool
MoeWake::Save(const std::vector<Features>& recordings, float threshold)
{
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  BFile file(_ConfigPath(kTemplatesFile).String(),
             B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
  if (file.InitCheck() != B_OK)
    return false;
  int32 version = 1, count = recordings.size();
  file.Write("MOEW", 4);
  file.Write(&version, 4);
  file.Write(&threshold, 4);
  file.Write(&count, 4);
  for (int32 i = 0; i < count; i++) {
    int32 frames = recordings[i].size() / kCoefficients;
    file.Write(&frames, 4);
    file.Write(recordings[i].data(), recordings[i].size() * sizeof(float));
  }
  return true;
}


bool
MoeWake::IsEnabled(void)
{
  BFile file(_ConfigPath(kEnabledFile).String(), B_READ_ONLY);
  char c = 0;
  return file.InitCheck() == B_OK && file.Read(&c, 1) == 1 && c == '1';
}


void
MoeWake::SetEnabled(bool enabled)
{
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  BFile file(_ConfigPath(kEnabledFile).String(),
             B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
  if (file.InitCheck() == B_OK)
    file.Write(enabled ? "1" : "0", 1);
}


// #pragma mark - MoeWakeListener


MoeWakeListener::MoeWakeListener(BMessenger target)
  : fTarget(target),
    fRecorder(NULL),
    fLock("MoeWakeListener"),
    fRing(kRingSamples)
{
}


MoeWakeListener::~MoeWakeListener(void)
{
  Stop();
}


status_t
MoeWakeListener::Start(void)
{
  if (fRecorder != NULL)
    return B_OK;

  {
    BAutolock lock(fLock);
    fPos = 0;
    fAcc = 0;
    fAccCount = 0;
    fLastIn = fLastOut = 0;
    fWarmup = kWarmupSamples;
    fWritten = 0;
    fFrameEnergy = 0;
    fFrameCount = 0;
    fFrames = 0;
    fFloor = 0;
    fSpeech = false;
    fLoudRun = fQuietRun = 0;
    fBurstStart = fBurstEnd = 0;
    fTooLong = false;
  }

  BMediaRoster* roster = BMediaRoster::Roster();
  media_node input;
  if (roster == NULL || roster->GetAudioInput(&input) != B_OK)
    return B_DEVICE_NOT_FOUND;

  BMediaRecorder* recorder = new BMediaRecorder("Moe wake word",
                                                B_MEDIA_RAW_AUDIO);
  media_format format;
  format.type = B_MEDIA_RAW_AUDIO;
  format.u.raw_audio = media_raw_audio_format::wildcard;
  recorder->SetAcceptedFormat(format);
  recorder->SetHooks(_Process, NULL, this);

  media_output output;
  int32 count = 0;
  status_t status = roster->GetFreeOutputsFor(input, &output, 1, &count,
                                              B_MEDIA_RAW_AUDIO);
  if (status == B_OK && count < 1)
    status = B_BUSY;
  if (status == B_OK)
    status = recorder->Connect(input, &output, &format);
  if (status == B_OK)
    status = recorder->Start();
  if (status != B_OK) {
    delete recorder;
    return status;
  }
  fRecorder = recorder;
  return B_OK;
}


void
MoeWakeListener::Stop(void)
{
  if (fRecorder == NULL)
    return;
  fRecorder->Stop();
  fRecorder->Disconnect();
  delete fRecorder;
  fRecorder = NULL;
}


void
MoeWakeListener::_Process(void* cookie, bigtime_t /*time*/, void* data,
                          size_t size, const media_format& format)
{
  ((MoeWakeListener*)cookie)->_Feed(data, size, format.u.raw_audio);
}


void
MoeWakeListener::_Feed(const void* data, size_t size,
                       const media_raw_audio_format& format)
{
  BAutolock lock(fLock);
  uint32 sampleSize = format.format & 0xf;
  int32 channels = std::max((int32)format.channel_count, (int32)1);
  if (sampleSize == 0 || format.frame_rate <= 0)
    return;
  size_t frames = size / (sampleSize * channels);
  const uint8* p = (const uint8*)data;

  for (size_t i = 0; i < frames; i++) {
    float sum = 0;
    for (int32 c = 0; c < channels; c++, p += sampleSize) {
      switch (format.format) {
        case media_raw_audio_format::B_AUDIO_FLOAT:
          sum += *(const float*)p;
          break;
        case media_raw_audio_format::B_AUDIO_INT:
          sum += *(const int32*)p / 2147483648.0f;
          break;
        case media_raw_audio_format::B_AUDIO_SHORT:
          sum += *(const int16*)p / 32768.0f;
          break;
        case media_raw_audio_format::B_AUDIO_UCHAR:
          sum += (*p - 128) / 128.0f;
          break;
        case media_raw_audio_format::B_AUDIO_CHAR:
          sum += *(const int8*)p / 128.0f;
          break;
      }
    }
    // Down to 16 kHz: the average of the input samples in each one
    fAcc += sum / channels;
    fAccCount++;
    fPos += kRate;
    if (fPos < format.frame_rate)
      continue;
    fPos -= format.frame_rate;
    float in = fAcc / fAccCount;
    fAcc = 0;
    fAccCount = 0;

    // DC blocker; the first quarter second, while the microphone
    // settles, is not used
    if (fWarmup == kWarmupSamples)
      fLastIn = in;
    float s = in - fLastIn + 0.99f * fLastOut;
    fLastIn = in;
    fLastOut = s;
    if (fWarmup > 0) {
      fWarmup--;
      continue;
    }
    s = std::max(-1.0f, std::min(1.0f, s));

    fRing[fWritten % kRingSamples] = (int16)(s * 32767);
    fWritten++;
    fFrameEnergy += s * s;
    if (++fFrameCount == kFrameSamples) {
      _Frame(sqrtf(fFrameEnergy / kFrameSamples));
      fFrameEnergy = 0;
      fFrameCount = 0;
    }
  }
}


void
MoeWakeListener::_Frame(float rms)
{
  fFrames++;
  if (fFrames <= kFloorFrames) {
    // The room, before anything is judged
    fFloor += rms / kFloorFrames;
    return;
  }

  float start = std::max(fFloor * 3.0f, 0.012f);
  float keep = std::max(fFloor * 1.8f, 0.008f);
  if (!fSpeech) {
    if (rms > start) {
      if (++fLoudRun >= kStartFrames) {
        fSpeech = true;
        fTooLong = false;
        fQuietRun = 0;
        fBurstStart = std::max((int64)0, fWritten
          - (int64)(fLoudRun + kPreRollFrames) * kFrameSamples);
        fBurstEnd = fWritten;
      }
    } else {
      fLoudRun = 0;
      // Follows the room: down quickly, up slowly
      fFloor += (rms - fFloor) * (rms < fFloor ? 0.1f : 0.02f);
    }
    return;
  }

  if (rms > keep) {
    fQuietRun = 0;
    fBurstEnd = fWritten;
  } else {
    fQuietRun++;
  }
  if (fWritten - fBurstStart > kMaxBurst + kPreRollFrames * kFrameSamples)
    fTooLong = true;               // talking, not calling Moe
  if (fQuietRun < kEndFrames)
    return;

  fSpeech = false;
  fLoudRun = 0;
  int64 end = std::min(fWritten, fBurstEnd + kFrameSamples * 5);
  int64 begin = std::max(fBurstStart, fWritten - kRingSamples + 1);
  if (fTooLong || end - begin < kMinBurst)
    return;

  std::vector<int16> burst(end - begin);
  for (int64 i = begin; i < end; i++)
    burst[i - begin] = fRing[i % kRingSamples];
  BMessage message(MOE_WAKE_SEGMENT);
  message.AddData("pcm", B_RAW_TYPE, burst.data(),
                  burst.size() * sizeof(int16));
  fTarget.SendMessage(&message);
}


// #pragma mark - MoeWakeRecordWindow


static const uint32 kMsgCancel = 'Wkcn';


MoeWakeRecordWindow::MoeWakeRecordWindow(BMessenger notify)
  : BWindow(BRect(240, 240, 600, 380), B_TRANSLATE("Record the wake word"),
            B_TITLED_WINDOW, B_NOT_RESIZABLE | B_NOT_ZOOMABLE
            | B_AUTO_UPDATE_SIZE_LIMITS | B_CLOSE_ON_ESCAPE),
    fNotify(notify),
    fDone(false)
{
  BStringView* intro = new BStringView("intro",
    B_TRANSLATE("Say \"Hey Moe\", then pause for a moment."));
  BStringView* hint = new BStringView("hint",
    B_TRANSLATE("Say it the way you will call me, each time once."));
  fCount = new BStringView("count", "");
  BFont bold(be_bold_font);
  bold.SetSize(bold.Size() * 1.3);
  fCount->SetFont(&bold);
  fStatus = new BStringView("status", "");
  fCancel = new BButton("cancel", B_TRANSLATE("Cancel"),
                        new BMessage(kMsgCancel));

  BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_DEFAULT_SPACING)
    .SetInsets(B_USE_WINDOW_SPACING)
    .Add(intro)
    .Add(hint)
    .Add(fCount)
    .Add(fStatus)
    .AddGroup(B_HORIZONTAL)
      .AddGlue()
      .Add(fCancel)
    .End()
  .End();
  _Update();

  BMessage record(MOE_WAKE_RECORD);
  record.AddBool("start", true);
  record.AddMessenger("reply_to", BMessenger(this));
  be_app->PostMessage(&record);
}


void
MoeWakeRecordWindow::_Update(void)
{
  BString text;
  if (fDone) {
    fCount->SetText(B_TRANSLATE("Done!"));
    return;
  }
  text.SetToFormat(B_TRANSLATE("Recording %d of %d"),
                   (int)fRecordings.size() + 1, (int)MoeWake::kRecordings);
  fCount->SetText(text.String());
}


void
MoeWakeRecordWindow::MessageReceived(BMessage* msg)
{
  switch (msg->what) {
    case MOE_WAKE_SAMPLE:
    {
      const void* data;
      ssize_t size;
      if (fDone || msg->FindData("features", B_RAW_TYPE, &data, &size)
          != B_OK)
        break;
      MoeWake::Features features((const float*)data,
                                 (const float*)data + size / sizeof(float));
      if (features.size() / MoeWake::kCoefficients < 25) {
        fStatus->SetText(B_TRANSLATE("Too short, say it again."));
        break;
      }
      fRecordings.push_back(features);
      fStatus->SetText(B_TRANSLATE("Got it."));
      if ((int32)fRecordings.size() < MoeWake::kRecordings) {
        _Update();
        break;
      }

      float threshold = MoeWake::Threshold(fRecordings);
      moe_log("wake", "recorded %d times, threshold %.2f",
              (int)fRecordings.size(), threshold);
      fDone = true;
      BMessage stop(MOE_WAKE_RECORD);
      stop.AddBool("start", false);
      be_app->PostMessage(&stop);
      if (!MoeWake::Save(fRecordings, threshold)) {
        fStatus->SetText(B_TRANSLATE("Could not save the recordings."));
      } else {
        MoeWake::SetEnabled(true);
        be_app->PostMessage(MOE_WAKE_RELOAD);
        fNotify.SendMessage(MOE_WAKE_RECORDED);
        fStatus->SetText(B_TRANSLATE("Now say \"Hey Moe\" to call me."));
      }
      fCancel->SetLabel(B_TRANSLATE("Close"));
      _Update();
      break;
    }

    case kMsgCancel:
      PostMessage(B_QUIT_REQUESTED);
      break;

    default:
      BWindow::MessageReceived(msg);
      break;
  }
}


bool
MoeWakeRecordWindow::QuitRequested(void)
{
  if (!fDone) {
    BMessage stop(MOE_WAKE_RECORD);
    stop.AddBool("start", false);
    be_app->PostMessage(&stop);
  }
  return true;
}


void
MoeWake::History(const char* line)
{
  BString path = _ConfigPath(kHistoryFile);
  BEntry entry(path.String());
  off_t size = 0;
  if (entry.GetSize(&size) == B_OK && size > kHistoryMax) {
    BString old(kHistoryFile);
    old << ".old";
    BEntry(_ConfigPath(old.String()).String()).Remove();
    entry.Rename(_ConfigPath(old.String()).String());
  }
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  BFile file(path.String(), B_WRITE_ONLY | B_CREATE_FILE | B_OPEN_AT_END);
  if (file.InitCheck() != B_OK)
    return;
  time_t now = time(NULL);
  char stamp[32];
  struct tm local;
  strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S",
           localtime_r(&now, &local));
  BString text(stamp);
  text << "\t" << line << "\n";
  file.Write(text.String(), text.Length());
}
