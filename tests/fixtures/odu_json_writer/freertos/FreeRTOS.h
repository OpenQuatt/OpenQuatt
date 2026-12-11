#pragma once

struct portMUX_TYPE {
  int owner{0};
};

#define portMUX_INITIALIZER_UNLOCKED \
  portMUX_TYPE {}
#define portENTER_CRITICAL(mux) \
  do {                          \
    (void)(mux);                \
  } while (0)
#define portEXIT_CRITICAL(mux) \
  do {                         \
    (void)(mux);               \
  } while (0)
