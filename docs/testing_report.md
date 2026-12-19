# Restaurant Kitchen System Testing Report

## Test scope

This report documents verification performed on the current project state. It describes real build, process, lifecycle, integration, and xv6 tests rather than source-only inspection.

## Build verification

### Result: PASS

A clean build directory named `build-clean` was used.

Commands:

```sh
cmake -S . -B build-clean -DCMAKE_BUILD_TYPE=Debug
cmake --build build-clean -j"$(nproc)"
```

Verified results:

- CMake found Qt 5 Widgets.
- CMake found POSIX Threads.
- C++17 was configured.
- Qt `AUTOMOC` generated the required metadata.
- `restaurant_system` linked successfully.
- `restaurant_worker` linked successfully.
- `restaurant_integration_smoke` linked successfully.
- No source compilation or linker error remained.

## Qt startup verification

### Result: PASS

Command:

```sh
QT_QPA_PLATFORM=offscreen build-clean/bin/restaurant_system
```

The application created and initialized `QApplication` and `RestaurantWindow`. The smoke process exited after the timeout because it was launched intentionally for a fixed-duration startup check.

This verifies Qt initialization and executable startup, but it does not replace the interactive GUI test described below.

## Integration smoke test

### Result: PASS

CTest command:

```sh
ctest --test-dir build-clean --output-on-failure
```

CTest result:

```text
1/1 tests passed, 0 tests failed
Total Test time: approximately 2.43 seconds
```

The exact test executable is `build-clean/bin/restaurant_integration_smoke`.

### Workload

The test creates ten orders with the following dish counts:

| Order | Dish count |
|---:|---:|
| 1 | 4 |
| 2 | 2 |
| 3 | 2 |
| 4 | 2 |
| 5 | 1 |
| 6 | 1 |
| 7 | 2 |
| 8 | 1 |
| 9 | 2 |
| 10 | 1 |

Every order has a one-second simulated cooking duration and a one-second delivery duration.

### Assertions

The test verifies:

1. all ten orders receive their expected number of dish records;
2. all dishes for every order reach `Ready`;
3. each order receives a separate chef process for the order;
4. bills use the correct `$12.50` per-dish total;
5. every bill reaches `Paid` and `Delivered`;
6. the test finishes within ten seconds.

## POSIX process verification

### Result: PASS

The integration test uses real child process creation. `PosixWorkerProcess` creates stdin and stdout pipes, calls `fork()`, calls `dup2()` in the child, and calls `execv()` for `restaurant_worker`.

The test observed chef PIDs in the Kitchen records and verified that Order 1 used its own process behavior.

### Child cleanup

The POSIX process adapter uses `waitpid(..., WNOHANG)` and tracks `SIGCHLD`. Normal controller destruction:

- terminates active children;
- waits up to 300 ms;
- sends `SIGKILL` if needed;
- waits again;
- closes pipe descriptors;
- removes FIFO paths.

After verification, no `restaurant_system`, `restaurant_worker`, or `restaurant_integration_smoke` process remained.

## FIFO verification

### Result: PASS

The application creates and uses:

| Path | Direction | Verified format |
|---|---|---|
| `/tmp/orders_fifo` | Orders → Kitchen | `order\|table\|dishes` |
| `/tmp/ready_fifo` | Kitchen → Billing | `order\|dish\|READY\|cookingSeconds` |
| `/tmp/status_fifo` | Billing → Orders | `order\|PAID\|DELIVERED` |

The reader thread:

- opens the module's input FIFO in non-blocking read-only mode;
- polls the input FIFO;
- buffers partial reads;
- splits complete lines on newline;
- dispatches complete messages to the Qt thread through `QMetaObject::invokeMethod`;
- remains joined and stopped during shutdown.

Each payload is carried in a `DATA|messageId|payload` frame and acknowledged with `ACK|sourceEndpoint|messageId`. Message IDs include a session UUID and sequence number. Unacknowledged payloads remain pending and retry without a fixed retry limit; duplicate IDs are delivered to the module callback once. On shutdown, unacknowledged payloads are reported as failures. The FIFO reliability regression stops Kitchen reception, checks that the message remains pending, starts Kitchen and Billing, then verifies delivery, acknowledgement, and duplicate suppression.

The application holds an exclusive instance lock while it owns the three paths. Cleanup removes only FIFOs created by that instance whose device and inode still match; a sentinel-file regression verifies unrelated files remain untouched.

## Thread and synchronization verification

### Result: PASS

Verified resource implementation:

- 10-slot unnamed semaphore for active orders;
- 3-slot unnamed semaphore for free stoves;
- 2-slot unnamed semaphore for free riders;
- mutex-protected Kitchen cooking queue;
- mutex-protected Billing bills and sales;
- mutex-protected chef-task queue;
- two Kitchen chef pthreads;
- at most two concurrent cooking tasks despite three available stove permits, preserving the two-thread requirement;
- custom-stack pthread attribute for the second Kitchen chef thread;
- Billing worker pthread;
- detached Billing delivery-tracker pthread;
- POSIX FIFO writer thread.

No active FIFO-reader or worker thread remains after normal shutdown.

## Pause and resume verification

### Result: IMPLEMENTED; interactive confirmation pending

The implementation puts chef processes into process groups and calls:

```cpp
killpg(pid, SIGSTOP);
killpg(pid, SIGCONT);
```

This makes the underlying chef processes stop and continue. It is not only a GUI flag.

Interactive verification should confirm:

1. chef progress freezes after Pause;
2. process state changes to stopped;
3. progress continues after Resume;
4. no duplicated dish completion occurs.

## xv6 verification

### Result: PASS

The xv6-public source tree was built and booted with QEMU:

```sh
cd xv6/xv6-public-master
make
make qemu-nox
```

Inside xv6, these programs were run:

```text
forkcounttest
schedtest
syscalltest
```

Captured output:

```text
forkcount before fork: 2
child forkcount: 3
parent forkcount: 3
schedcount start: 9
schedcount after sleep: 15
pid=6 syscallcount=5
```

### Counter semantics

#### `getforkcount`

- the counter belongs to each process;
- `fork()` increments the successful parent's counter;
- the child copies the parent's resulting counter;
- the child and parent start later operations from their own counter values.

#### `getschedcount`

- the scheduler increments `p->schedcount` immediately before `swtch()` switches to the selected process;
- the value is process-specific;
- repeated scheduling selections increase it.

#### `getsyscount`

- valid system-call dispatch increments `curproc->syscount`;
- unknown system calls do not increment it;
- the test reports the count after `getpid()` and `uptime()` calls.
