// Port settings remembered between launches in sm2.ini beside the executable.
// change. Command-line flags win over the file for that session. Test runs (--background) neither read nor write it.
#pragma once

void settings_mark_cli(const char *key); // a command-line flag set this setting: the file must not override it
void settings_load();                    // after the command line, once the port folder is known
void settings_save();

#include "sm2_keys.h"
#include "sm2_padmap.h"
uint32_t binding_revision();
sm2keys::Bindings key_bindings();
sm2pad::Map pad_map();
bool set_key_bindings(const sm2keys::Bindings &keys);
bool set_pad_map(const sm2pad::Map &pad);
