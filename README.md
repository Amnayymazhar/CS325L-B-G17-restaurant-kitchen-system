# Restaurant Kitchen System

Restaurant Kitchen System is a single Qt desktop application that demonstrates the complete restaurant order lifecycle while using real Linux/POSIX operating-system mechanisms.

The project is an implementation of Operating Systems Lab course project B3:

| Member | Module | Responsibility |
|---|---|---|
| Amna Mazhar | Order Terminals | Accept and queue customer orders |
| Waseela Khan | Kitchen | Cook dishes with chefs and stoves |
| Khalil Hussain | Billing & Delivery | Create bills and manage riders |

The application, its POSIX workers, and its xv6 work are independent projects inside this repository. The Qt application does not pretend to be xv6 and does not replace any xv6 behavior.

## System in one sentence

When an order is placed, a terminal worker sends it to the Kitchen; the Kitchen starts one real chef process per active order and cooks each dish for its menu-defined duration; ready information goes to Billing, which creates a bill and dispatches a rider; the rider's delivered/paid status returns to Orders.

## Validation

The application depends on Linux/POSIX facilities. Build and test results are
environment-specific; use the commands in [Building](#building) and
[Testing](#testing) to validate the current checkout.

## How the application is organized

```text
restaurant-system/
├── CMakeLists.txt
├── README.md
├── src/
│   ├── main.cpp
│   ├── domain/
│   │   └── Records.h
│   ├── modules/
│   │   ├── Module1-249588/
│   │   ├── Module2-249575/
│   │   └── Module3-249578/
│   ├── services/
│   │   ├── RestaurantController.h/.cpp
│   │   └── PosixWorkerProcess.h/.cpp
│   ├── ui/
│   │   ├── RestaurantWindow.h
│   │   ├── DashboardWindow.cpp
│   │   ├── components/
│   │   └── panels/
│   └── worker.cpp
├── tests/
│   ├── chef_failure_recovery.cpp
│   ├── fifo_reliability.cpp
│   ├── integration_smoke.cpp
│   └── kitchen_scheduler.cpp
├── docs/
│   └── testing_report.md
└── xv6-riscv/
```

### Central entry point

`src/main.cpp` is the only application entry point. It:

1. creates `QApplication`;
2. gives the process an application name;
3. creates `RestaurantWindow`;
4. shows the main window;
5. enters the Qt event loop.

### Central integration controller

`src/modules/Module1-249588/OrderTerminalModule.cpp` owns order validation, order records and status, the terminal queue capacity, terminal workers, and Orders IPC. `src/services/RestaurantController.cpp` coordinates handoffs between the modules and publishes Qt signals for the GUI. Modules own their endpoint usage and module-specific queues; the low-level FIFO and process adapters remain shared services.

The controller is not a module implementation for all features. Terminal, Kitchen, and Billing details remain in their own directories under `src/modules/`.

### Module ownership

#### Order Terminals

The Orders module owns:

- waiting-order capacity and its 10-order semaphore;
- order validation, order records, and order-status transitions;
- FCFS/Round Robin selection;
- FIFO 1 writer queues;
- a detached FIFO 1 writer pthread with coordinated shutdown;
- terminal scheduling state;
- terminal order waiting measurements.

Its implementation is divided by responsibility: `OrderTerminalModule.cpp` handles module setup and scheduling state, `OrderTerminalOrders.cpp` handles validation and order records, `OrderTerminalWorkers.cpp` handles terminal child processes and pipes, and `OrderTerminalIpc.cpp` handles FIFO lifecycle and dispatch.

#### Kitchen

The Kitchen module owns:

- cooking task queue and cooking mutex;
- three-stove semaphore;
- SJF/Priority pending-dish selection;
- queued and active dish records, progress, and cooking measurements;
- Chef worker process lifecycle, failure recovery, and stove assignment;
- two POSIX cooking pthreads;
- pause/resume and cooking-task cancellation;
- FIFO 1 reads and FIFO 2 writes.

Its implementation is divided by responsibility: `KitchenModule.cpp` handles setup and stove resources; `KitchenCooking.cpp` handles cooking threads and pause/cancel behavior; `KitchenScheduling.cpp` owns dish records, the pending queue, and SJF/Priority selection; `KitchenWorkers.cpp` owns Chef child processes, cooking progress, and failure recovery; `KitchenIpc.cpp` handles the Kitchen FIFO endpoint. The controller coordinates handoffs to Orders and Billing.

#### Billing & Delivery

The Billing module owns:

- rider semaphore with capacity two;
- bill records, sales totals, and delivery queue;
- bill and sales mutex;
- billing worker thread;
- detached delivery-tracker thread;
- First Fit/Best Fit memory-block allocation;
- bill fragmentation measurements;
- rider process lifecycle, progress, failure recovery, and delivery signals;
- FIFO 2 ready reads and FIFO 3 delivery-status writes.

Its implementation is divided by responsibility: `BillingDeliveryModule.cpp` handles memory allocation, module state, and lifecycle; `BillingDeliveryBilling.cpp` handles bill calculation results, queued billing, and rider dispatch; `BillingDeliveryWorkers.cpp` owns rider processes, output/progress, signal completion, and failure recovery; `BillingDeliveryIpc.cpp` handles the Billing FIFO endpoints.

## Main Qt interface

The module widgets are owned by their module folders:

- `src/modules/Module1-249588/ui/OrdersPanel.*`
- `src/modules/Module2-249575/ui/KitchenPanel.*`
- `src/modules/Module3-249578/ui/DeliveryPanel.*`

The shared application shell in `src/ui/DashboardWindow.cpp` embeds these widgets as tabs and coordinates them through `RestaurantController`.

The Orders screen is a mouse-focused terminal:

- a selectable grid of 20 tables;
- a searchable menu with category filters;
- interactive menu cards with visible prices;
- a live cart with add/remove quantity controls;
- menu-defined cooking-time labels on each dish card;
- scheduling and Kitchen pause/resume controls;
- bottom-right system notifications for success and validation errors;
- flat colors and a no-gradient, no-pulse visual style.

The main window contains:

- a live restaurant overview;
- active order, chef, rider, and sales metrics;
- an Orders tab for order entry;
- a Kitchen tab for dish and chef status;
- a Billing & Delivery tab for bills and riders;
- an Experiments tab for scheduling and pause measurements;
- a shared status bar.

Qt GUI updates use signals and slots. Worker pipe reads, child reaping, FIFO reads, cooking work, and delivery work do not block the Qt event loop.

## POSIX process implementation

The project uses real Linux processes.

### `PosixWorkerProcess`

`src/services/PosixWorkerProcess.cpp` creates an anonymous stdin pipe and stdout pipe for every child. It then calls:

```cpp
fork();
dup2(...);
execv(...);
waitpid(..., WNOHANG);
```

The worker adapter:

- reads stdout through a dedicated pthread;
- keeps lines buffered until a newline arrives;
- reaps children with `waitpid(..., WNOHANG)`;
- handles `SIGCHLD`;
- emits Qt started, finished, and error signals;
- closes all child descriptors after completion.

### Worker executable

`src/worker.cpp` is one executable with three roles:

| Role | Arguments | Output |
|---|---|---|
| `terminal` | `terminal` | reads stdin commands and reports `ORDER|...` |
| `chef` | `chef` | accepts `COOK|dish=...|milliseconds=...` and reports progress and `DONE|...` |
| `rider` | `rider durationMs orderNumber` | reports `RIDING|...`, `DELIVERED|...`, and sends `SIGUSR1` |

The chef worker also installs `SIGALRM`. The rider worker reports delivery progress and sends `SIGUSR1` to the parent.

## Complete order lifecycle

1. The user selects a table and menu dishes; each dish has a menu-defined cooking duration, and the GUI currently submits a 45-second delivery duration.
2. The Orders module validates the text, creates the order record, and reserves one of the 10 terminal-queue slots.
3. A persistent terminal role is started or reused for the table.
4. The terminal process reports a newline-framed order through its anonymous stdout pipe.
5. Orders applies FCFS or Round Robin dispatch and writes FIFO 1.
6. Kitchen receives FIFO 1, creates queued dish records, and releases the terminal-queue slot.
7. Kitchen schedules individual dishes and acquires one of three stove permits.
8. Kitchen creates or reuses a chef child for the order; one of two Kitchen pthreads times each dish and signals the child with `SIGALRM` at completion.
9. Kitchen processes the child's `DONE|...` event, updates its dish record, and writes ready dish information through FIFO 2.
10. Billing receives FIFO 2 and creates a bill only after all dish-ready records arrive.
11. The bill is calculated from the shared menu catalogue, including 10% tax.
12. A rider is acquired and a rider process starts.
13. The rider sends progress and a delivered notification.
14. The rider reports completion with queued real-time signal data; Billing also verifies its worker output.
15. Billing releases the allocated bill block and writes `order|PAID|DELIVERED` through FIFO 3.
16. Orders receives FIFO 3 and records the delivery completion.

## Named FIFO protocols

The three FIFOs are created in `/tmp` with mode `0600`. A non-blocking `O_RDONLY` reader buffers partial reads until a newline is found. An instance lock prevents two application instances from sharing the paths; shutdown unlinks only FIFO inodes created and still owned by that instance.

Each payload is wrapped in `DATA|messageId|payload`. The message ID contains the endpoint, process ID, session UUID, and sequence number. The receiver acknowledges accepted messages with `ACK|sourceEndpoint|messageId`; acknowledgements travel over the existing three-FIFO ring. Unacknowledged messages remain queued and retry until acknowledged or an explicit shutdown failure is reported. Receivers deduplicate message IDs.

### FIFO 1: Orders to Kitchen

Path:

```text
/tmp/orders_fifo
```

Format:

```text
order|table|dishes
```

Example:

```text
101|5|Chicken Burger@15,French Fries@8,Margherita Pizza@30
```

### FIFO 2: Kitchen to Billing

Path:

```text
/tmp/ready_fifo
```

Format:

```text
order|dish|READY|cookingSeconds
```

Example:

```text
101|Chicken Burger|READY|30
```

### FIFO 3: Billing to Orders

Path:

```text
/tmp/status_fifo
```

Format:

```text
order|PAID|DELIVERED
```

Example:

```text
101|PAID|DELIVERED
```

FIFO writes are newline-framed and queued by the module that owns the corresponding output endpoint. Failed writes are surfaced with the affected order ID.

## POSIX synchronization

| Resource | Mechanism | Limit |
|---|---|---|
| Orders terminal queue (until Kitchen accepts the order) | unnamed `sem_t` | 10 |
| Free stoves | unnamed `sem_t` | 3 |
| Free riders | unnamed `sem_t` | 2 |
| Cooking queue | `pthread_mutex_t` | protects queue access |
| Bill list and sales | `pthread_mutex_t` | protects shared totals |
| Chef task queue | `pthread_mutex_t` | protects task insertion/removal |

The Kitchen creates two POSIX cooking pthreads. Each coordinates active cooking time and progress with its per-order chef child. Although the stove semaphore has three permits, the two cooking pthreads cap actual simultaneous cooking at two dishes; the third permit cannot increase cooking concurrency without violating the two-thread requirement.

## Scheduling algorithms

### Terminal: FCFS versus Round Robin

The Orders module dispatches actual queued FIFO 1 messages:

- FCFS: jobs run in arrival order;
- Round Robin: each job advances through one 250 ms service quantum per turn before dispatch.

The experiment graph uses measured queue waiting times from dispatched orders.

### Kitchen: SJF versus Priority

The controller schedules waiting dishes by:

- shortest cooking duration for SJF;
- highest explicit menu-catalogue priority for Priority.

Ties are resolved by cooking duration, order number, then dish name. The selected policy is recorded with each completed dish's measured turnaround.

### Billing: First Fit versus Best Fit

The billing module maintains fixed memory blocks and allocates a block for each bill:

- First Fit selects the first available block large enough;
- Best Fit selects the smallest available block large enough.

The experiment records actual allocation waste for the selected policy and subtracts it when that order releases its block.

## Kitchen pause and resume

Pause and Resume are real process-group operations:

1. the controller pauses the Kitchen cooking pthreads and sends `SIGSTOP` to each active chef process group;
2. paused time is excluded from active cooking duration;
3. Resume wakes the pthreads and calls `killpg(..., SIGCONT)`;
4. each dish continues with its remaining active duration, then the Kitchen pthread sends `SIGALRM` to its chef child.

The controller records pause start and duration and includes the pause duration in the experiment snapshot.

## Signals

| Signal | Component | Behavior |
|---|---|---|
| `SIGCHLD` | `PosixWorkerProcess` | child termination is observed and reaped with `waitpid()` |
| `SIGALRM` | Kitchen pthread to chef worker | reports completion of the current dish |
| `SIGUSR1` | rider to controller | compatibility delivery notification |
| `SIGRTMIN` | rider to controller | queues delivery completion without standard-signal coalescing |
| `SIGINT` | controller | starts coordinated shutdown |
| `SIGSTOP` | chef process group | pauses chefs |
| `SIGCONT` | chef process group | resumes chefs |

## Shutdown

Normal controller destruction or `SIGINT` does the following:

1. sets the shutdown state;
2. stops Billing threads;
3. stops each FIFO writer; it joins joinable writers and waits for the detached Orders writer to exit;
4. stops and joins each FIFO reader thread;
5. terminates active child processes;
6. waits briefly for graceful exit;
7. sends `SIGKILL` if a worker still remains;
8. removes the three named FIFOs.

The destructor is designed so no child is left running because of normal application exit.

## Building

Install dependencies on Debian/Ubuntu:

```sh
sudo apt update
sudo apt install -y cmake build-essential qtbase5-dev
```

Configure and build from a clean directory:

```sh
cd restaurant-system
cmake -S . -B build-clean -DCMAKE_BUILD_TYPE=Debug
cmake --build build-clean -j"$(nproc)"
```

Both binaries are placed in `build-clean/bin`:

- `restaurant_system`
- `restaurant_worker`

## Running

Run the Qt application with both executable paths present:

```sh
cd restaurant-system
build-clean/bin/restaurant_system
```

For a desktop session that inherits Snap Qt environment variables, a known-safe launch is:

```sh
env -u LD_LIBRARY_PATH \
    -u QT_PLUGIN_PATH \
    QT_QPA_PLATFORM=xcb \
    build-clean/bin/restaurant_system
```

Use the offscreen platform for non-desktop smoke testing:

```sh
QT_QPA_PLATFORM=offscreen build-clean/bin/restaurant_system
```

## Testing

Run the full CTest suite (4 tests: `restaurant_integration_smoke`, `restaurant_chef_failure_recovery`, `restaurant_fifo_reliability`, and `restaurant_kitchen_scheduler`):

```sh
ctest --test-dir build-clean --output-on-failure
```

The integration executable creates seven single-dish orders and verifies:

- all expected dishes reach Ready without duplicate cooking;
- bill totals match the menu catalogue, including tax;
- all orders become paid and Delivered through the FIFO workflow;
- each order gets a separate chef process;
- cooking progress pauses and resumes as expected, and cooking duration and stove assignment checks pass.

Run it directly for verbose process diagnostics:

```sh
build-clean/bin/restaurant_integration_smoke
```

## xv6

The xv6 source tree is `xv6-riscv/`.

It contains a port of xv6-public with:

- `getforkcount()`;
- `getschedcount()`;
- `getsyscount()`;
- `forkcounttest`;
- `schedtest`;
- `syscalltest`.

Build and boot:

```sh
cd xv6-riscv
make
make qemu
```

Inside xv6:

```text
forkcounttest
schedtest
syscalltest
```

## Documentation

- Testing notes: `docs/testing_report.md`
- xv6 upstream README: `xv6-riscv/README`
