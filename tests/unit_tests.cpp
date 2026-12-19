/*
 * Moe-AI unit tests: the words that decide what Moe does without a
 * model. Run on Haiku: make -C tests && tests/unit_tests
 */


#include <stdio.h>
#include <String.h>
#include "MoeGeminiClient.h"
#include "MoeMemory.h"
#include "MoeScreenText.h"


static int sFailed = 0, sPassed = 0;


static void
_Expect(bool ok, const char* what, const char* text)
{
  if (ok) {
    sPassed++;
    return;
  }
  sFailed++;
  printf("FAIL %s: \"%s\"\n", what, text);
}


static void
_YesOrNo(void)
{
  const char* yes[] = { "sì", "Sì, fallo.", "ok", "Moe, vai pure",
    "va bene", "certo, grazie", "yes please", NULL };
  const char* no[] = { "no", "No, grazie.", "annulla", "lascia stare",
    "non farlo", "stop", "lascia perdere", "niente", "don't do it",
    NULL };
  const char* neither[] = { "puoi aprire il browser?", "sì, e poi apri la "
    "posta", "che ore sono", "", "boh", NULL };
  for (int i = 0; yes[i] != NULL; i++)
    _Expect(moe_yes_or_no(yes[i]) == 1, "yes", yes[i]);
  for (int i = 0; no[i] != NULL; i++)
    _Expect(moe_yes_or_no(no[i]) == -1, "no", no[i]);
  for (int i = 0; neither[i] != NULL; i++)
    _Expect(moe_yes_or_no(neither[i]) == 0, "neither", neither[i]);
}


static void
_Secrets(void)
{
  const char* secret[] = { "la mia password è gattino", "il PIN è 1234",
    "IBAN IT60X0542811101000000123456", "il codice è 482913",
    "my API key is abc", "carta di credito scade a maggio", NULL };
  const char* plain[] = { "scrivo le lettere con StyledEdit",
    "spingi il pulsante verde", "preferisco risposte brevi",
    "mia figlia si chiama Anna", "alle 15:30 ho il medico", NULL };
  for (int i = 0; secret[i] != NULL; i++)
    _Expect(MoeMemory::LooksSecret(secret[i]), "secret", secret[i]);
  for (int i = 0; plain[i] != NULL; i++)
    _Expect(!MoeMemory::LooksSecret(plain[i]), "not secret", plain[i]);
}


static void
_Dangerous(void)
{
  const char* dangerous[] = { "Elimina", "Delete", "Sposta nel cestino",
    "Invia", "Send", "Rispondi a tutti", "Paga ora", "Acquista",
    "Accedi", "Esci", "Quit", "Salva", NULL };
  const char* harmless[] = { "Va bene", "OK", "Annulla", "Apri",
    "Cerca", "Avanti", "Indietro", NULL };
  for (int i = 0; dangerous[i] != NULL; i++)
    _Expect(MoeScreenText::IsDangerous(dangerous[i]), "dangerous",
            dangerous[i]);
  for (int i = 0; harmless[i] != NULL; i++)
    _Expect(!MoeScreenText::IsDangerous(harmless[i]), "harmless",
            harmless[i]);
}


int
main(void)
{
  _YesOrNo();
  _Secrets();
  _Dangerous();
  printf("%d passed, %d failed\n", sPassed, sFailed);
  return sFailed == 0 ? 0 : 1;
}
