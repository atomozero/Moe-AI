/*
 * voice_replay: asks Moe's model client recorded questions, as the voice
 * would, and prints each answer and how long it took. The questions are
 * WAV files, 16-bit, any rate and channels: recorded, or made with
 *   espeak-ng -v it -w q1.wav "Che ore sono?"
 * Usage: voice_replay q1.wav q2.wav ...
 * It uses the real settings, model and screen: actions are done.
 */


#include <Application.h>
#include <File.h>
#include <Message.h>
#include <MessageRunner.h>
#include <OS.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <vector>
#include "MoeDefs.h"
#include "MoeGeminiClient.h"


// The samples of a 16-bit PCM WAV file, as 16 kHz mono, with 0.3 s of
// quiet before and after it, as the microphone would give them
static bool
_LoadWav(const char* path, std::vector<int16>& out)
{
  BFile file(path, B_READ_ONLY);
  off_t size = 0;
  if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK || size < 44)
    return false;
  std::vector<uint8> data(size);
  if (file.Read(data.data(), size) != size
      || memcmp(data.data(), "RIFF", 4) != 0
      || memcmp(data.data() + 8, "WAVE", 4) != 0)
    return false;
  uint32 rate = 0;
  uint16 channels = 0, bits = 0;
  const uint8* samples = NULL;
  size_t count = 0;
  for (size_t at = 12; at + 8 <= (size_t)size; ) {
    uint32 length;
    memcpy(&length, data.data() + at + 4, 4);
    if (memcmp(data.data() + at, "fmt ", 4) == 0 && length >= 16) {
      memcpy(&channels, data.data() + at + 10, 2);
      memcpy(&rate, data.data() + at + 12, 4);
      memcpy(&bits, data.data() + at + 22, 2);
    } else if (memcmp(data.data() + at, "data", 4) == 0) {
      samples = data.data() + at + 8;
      // espeak-ng writes to a pipe with a length it cannot know
      size_t left = size - at - 8;
      count = (length == 0 || length > left ? left : length);
      break;
    }
    at += 8 + length + (length & 1);
  }
  if (samples == NULL || bits != 16 || channels == 0 || rate == 0)
    return false;
  size_t frames = count / 2 / channels;
  std::vector<float> mono(frames);
  for (size_t i = 0; i < frames; i++) {
    float sum = 0;
    for (int c = 0; c < channels; c++) {
      int16 value;
      memcpy(&value, samples + (i * channels + c) * 2, 2);
      sum += value;
    }
    mono[i] = sum / channels;
  }
  // Resampled with a windowed sinc that keeps below 7.2 kHz: without
  // it, what is above 8 kHz comes back as noise and words are misheard
  const int kTaps = 16;
  double cutoff = 7200.0 / rate;            // of the input rate
  size_t outFrames = (size_t)((double)frames * 16000 / rate);
  out.assign(4800, 0);
  for (size_t i = 0; i < outFrames; i++) {
    double where = (double)i * rate / 16000;
    long center = (long)where;
    double sum = 0, weights = 0;
    for (long k = center - kTaps + 1; k <= center + kTaps; k++) {
      if (k < 0 || k >= (long)frames)
        continue;
      double x = k - where;
      double sinc = x == 0 ? 2 * cutoff
        : sin(2 * M_PI * cutoff * x) / (M_PI * x);
      double window = 0.5 + 0.5 * cos(M_PI * x / kTaps);
      sum += mono[k] * sinc * window;
      weights += sinc * window;
    }
    double value = weights != 0 ? sum / weights : 0;
    out.push_back((int16)std::max(-32768.0, std::min(32767.0, value)));
  }
  out.insert(out.end(), 4800, 0);
  return true;
}


class VoiceReplay : public BApplication {
public:
  VoiceReplay(int argc, char** argv)
    : BApplication("application/x-vnd.atomozero.Moe-VoiceReplay"),
      fArgc(argc), fArgv(argv), fNext(1), fStart(0), fFailed(0) {}

  void ReadyToRun() { _AskNext(); }

  void MessageReceived(BMessage* message) {
    switch (message->what) {
      case MOE_VOICE_REPLY:
        printf("reply after %.1f s: %s\n", _Seconds(),
               message->GetString("text", ""));
        break;
      case MOE_VOICE_PROGRESS:
        printf("step after %.1f s: %s\n", _Seconds(),
               message->GetString("step", ""));
        break;
      case MOE_VOICE_AUDIO:
        printf("voice after %.1f s\n", _Seconds());
        _Done();
        break;
      case MOE_VOICE_ERROR:
        printf("error after %.1f s: %s\n", _Seconds(),
               message->GetString("text", ""));
        fFailed++;
        _Done();
        break;
      case 'next':
        _AskNext();
        break;
      default:
        BApplication::MessageReceived(message);
    }
  }

  int Failed() const { return fFailed; }

private:
  double _Seconds() { return (system_time() - fStart) / 1e6; }

  void _Done() {
    // The voice would speak now: a pause before the next question
    BMessage next('next');
    BMessageRunner::StartSending(this, &next, 3000000, 1);
  }

  void _AskNext() {
    if (fNext >= fArgc) {
      Quit();
      return;
    }
    const char* path = fArgv[fNext++];
    std::vector<int16> pcm;
    if (!_LoadWav(path, pcm)) {
      printf("%s: not a 16-bit WAV file\n", path);
      fFailed++;
      PostMessage('next');
      return;
    }
    size_t bytes = pcm.size() * 2;
    MoeGeminiClient* client = MoeGeminiClient::Client();
    // As the voice does: listening starts, the user speaks, then the
    // question goes out after the end pause
    client->PostMessage(MOE_LOCAL_WARM);
    snooze(bytes / 32 * 1000 + 700000);
    printf("ask %s (%.1f s of audio)\n", path, bytes / 32000.0);
    fStart = system_time();
    BMessage ask(MOE_VOICE_ASK);
    ask.AddData("pcm", B_RAW_TYPE, pcm.data(), bytes);
    ask.AddMessenger("reply_to", BMessenger(this));
    client->PostMessage(&ask);
  }

  int fArgc;
  char** fArgv;
  int fNext;
  bigtime_t fStart;
  int fFailed;
};


int
main(int argc, char** argv)
{
  if (argc < 2) {
    fprintf(stderr, "usage: %s question.wav ...\n", argv[0]);
    return 2;
  }
  VoiceReplay app(argc, argv);
  app.Run();
  return app.Failed() == 0 ? 0 : 1;
}
