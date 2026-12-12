#include "../../components/openquatt_decision_log/DecisionLogPaging.h"

#include <cassert>

using esphome::openquatt_decision_log::DecisionLogPage;

int main() {
  DecisionLogPage page{};
  assert(page.decode("42.20.100.5.2000"));
  assert(page.available(42, 100, 80, 60, 5));
  assert(page.page_end(60) == 84);
  assert(page.clock_matches(2000));
  assert(page.clock_matches(1999));
  assert(page.clock_matches(2001));
  assert(!page.clock_matches(2002));
  assert(!page.clock_matches(0));
  DecisionLogPage unsynchronized{};
  assert(unsynchronized.clock_matches(0));
  assert(!unsynchronized.clock_matches(2000));
  assert(!unsynchronized.clock_matches(1));
  // Overwrite several old records; subsequent pages continue by absolute position.
  page.values[DecisionLogPage::POSITION] = 84;
  assert(page.available(42, 104, 80, 60, 5));
  assert(page.page_end(60) == 148);
  size_t index = 0;
  assert(DecisionLogPage::index(84, 104, 80, index));
  assert(index == 60);
  assert(!DecisionLogPage::index(23, 104, 80, index));
  assert(!DecisionLogPage::index(104, 104, 80, index));
  assert(!page.available(42, 170, 80, 60, 5));
  assert(!page.available(42, 104, 80, 60, 6));
  assert(!page.available(43, 104, 80, 60, 5));
  assert(!page.available(42, 99, 80, 60, 5));
  page.values[DecisionLogPage::POSITION] = 148;
  assert(page.available(42, 104, 80, 60, 5));
  assert(page.page_end(60) == 160);
  page.values[DecisionLogPage::POSITION] = 161;
  assert(!page.available(42, 104, 80, 60, 5));
  assert(!page.decode("42.20.100.5"));
  assert(!page.decode("42.20.100.5.2000."));
  assert(!page.decode("42.20.100.5."));
  assert(!page.decode("42.-20.100.5.2000"));
  assert(!page.decode("42.18446744073709551616.100.5.2000"));
  assert(page.decode("42.0.0.5.2000"));
  assert(page.available(42, 0, 0, 0, 5));
  assert(page.page_end(0) == 0);
}
