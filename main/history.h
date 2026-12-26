// The latest problems, kept in flash and written to the log at every start, so a hiccup can be
// looked into afterwards: plug in USB, open the log and restart the remote.
#pragma once

void history_start(void); // after nvs_flash_init; also notes a crash that caused this start
void history_add(const char *format, ...) __attribute__((format(printf, 1, 2)));
