#pragma once

// Approve from the board: a Claude Code permission prompt, answered here.
// The app writes {"ask":{"id":N,"t":tool,"m":summary,"p":project,"c":chime}}
// to show one (`c`: chime for it, the alert chime setting) and {"ask":null}
// to clear it; a question adds "o":[labels] (2 to 4) and shows them as
// buttons instead of Allow / Deny, a tap sending {"ans":N,"ok":true,"i":k}; a tap on Allow or Deny sends
// {"ans":N,"ok":true|false} back. Nothing is answered without a tap.

void ui_ask_init(void);
bool ui_ask_is(const char* json);        // an `ask` write
void ui_ask_handle(const char* json);    // show or clear
bool ui_ask_touch(int x, int y, bool tap);   // modal: true while a prompt is open
bool ui_ask_open(void);
void ui_ask_test(void);                  // serial: a sample prompt (answers go nowhere)
void ui_ask_test_question(void);         // serial: a sample question
