#pragma once

constexpr int SHUT_RDWR = 2;

inline int shutdown(int, int) { return 0; }
