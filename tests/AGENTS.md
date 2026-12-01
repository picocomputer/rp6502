# Tests

Every test, executable and build piece here must carry its own weight, and
then some. Having some value is not enough. If you cannot say what a test
shows that no cheaper test shows, extend the test that already covers it,
or leave it out.

## Before you add anything

- A change is checked by the test that already owns the rule, extended by an
  assert. Find it first (see "One home per rule").
- A new case carries a one-line `catches:` comment naming the bug class no
  existing case catches.
- A new executable, Verilator model, ctest entry or firmware variant gives
  its reason in its CMake call.

## The level

- Test at the lowest level that can fail. C logic gets a C test. One RTL
  module's rules get a module test. The whole machine is only for what
  crosses between modules, or between firmware and fabric.
- Firmware C that touches registers goes through MMIO32, so its logic is
  tested in C in milliseconds.
- A machine executable boots once and runs its cases in forked children.
  Only a test whose subject is the boot boots on its own.
- Wait for a condition, polled every thousand clocks or so. Never wait a
  fixed number of frames or seconds unless that time is the subject.
- A test in tests/cpu runs on emu. It also runs on RTL only with
  `RTL "<what only the fabric can fail>"` in its CMake call.
- A host port's machine tests are boot, loading a ROM, the save path, and
  sleep and wake where the host has them. Its glue is tested in C and its
  modules in module tests.
- Hardware tests (tests/hil) check real timing and transports, not logic.

## One home per rule

Each rule is tested in one place: the file API in filetest, queue and paste
order in test_com, mouse selection in test_mouse, the key path in
test_input, keymaps in test_keymap, the renderer in tb_vga. A test runs on a
second bench (rtl, emu, libretro) only if that bench can fail it in a way
the first cannot.

## Size and time

- Sweeps sample: the ends, one either side of each boundary, a few odd
  values and a seeded random draw. Go through every value only when it takes
  under a second, or when every value is the point (Klaus's decimal mode).
- A sweep over states stops once each distinct state has been reached.
- Fuzzing uses a fixed seed in CI and prints it. RP6502_SEED overrides it.
- Each level has a ctest TIMEOUT: a C executable 6 s, a module test case
  15 s, a machine case 90 s, a whole entry 360 s. A test that needs more
  says why with `BUDGET_EXCEPTION "<what nothing cheaper shows>"` in its
  CMake call.
- CI prints the 10 slowest tests of each tree and its totals: test CPU,
  executables, models and ctest entries. A total past the committed
  baseline fails until the baseline is raised in review.

## Asserts

- A test must be able to fail. Break the line it guards, see it fail, then
  put the line back.
- Prefer an oracle (a C model, lockstep, a reference renderer) to a blessed
  value. Blessed values live in one table, written by one bless command.
- Do not restate the implementation: no pinned sizes or counts, no reading
  a register only to compare it with the same RTL.
- Do not test the testbench. The exceptions say why in the code: the
  multicycle monitor's self-test (a dead monitor would pass every other
  case), and psleep's woken-equals-never-slept reference (that is product
  behaviour).
- A parameter value no product builds is not tested. A parameter only tests
  use is removed.

## Executables and builds

- One executable per Verilator model, and one per C configuration (defines,
  machine.h, licence). New cases join the executable for their subject.
- One Verilator model per design. Where a parameter matters, one wrapper
  instantiates the shapes that ship.
- One bench library per tree. Test links never run LTO.
- Test ROMs are made at build time by the Python generators and tests/lib's
  assembler. C and C++ read addresses from generated .sym files or headers,
  never from hand copies.
- Each tree builds only its own tests: rtl the ones that need a model, sokol
  the C and emulator tests, libretro libretro's.
- One ctest entry per executable. Editing a test never reconfigures the
  tree.
- No ctest fixtures between a test and its judge: a test checks its own
  result.
