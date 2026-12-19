# Moe-AI tests

Built on Haiku from the sources in `../source`:

    make -C tests          # unit_tests and voice_replay
    make -C tests check    # builds and runs unit_tests

## unit_tests

Checks the words that decide what Moe does without asking a model:

- the spoken yes and no to a question ("sì, fallo", "lascia perdere");
- what is never remembered or kept in the history (passwords, PINs,
  IBANs, long numbers);
- the controls that need a spoken yes before Moe presses them
  ("Elimina", "Invia", "Paga").

It touches no settings and needs no network.

## voice_replay

Asks the model client recorded questions, as the voice would, and
prints each answer and how long it took:

    espeak-ng -v it -s 130 -w q1.wav "Che ore sono?"
    espeak-ng -v it -s 130 -w q2.wav "Premi il pulsante Va bene."
    tests/voice_replay q1.wav q2.wav

Any 16-bit WAV file works: it is turned into 16 kHz mono, as from the
microphone. It uses the real settings, model and screen, so **actions
are done**: a question the model mishears can change the volume or
click. Try it with nothing open that matters, and with a harmless
window to act on, for example:

    alert "Prova" "Annulla" "Va bene" &

The timings it prints are the ones the user waits for: from the end of
the question to the answer, and to the voice.
