# Test Coverage and Validation

## Current validation status

The current review verified source organization, CMake target membership, and
the end-to-end Billing/Delivery call paths by inspection. It did not complete
a build or execute tests: CMake, CTest, and C++ compilers are unavailable in the
Windows shell, and the WSL toolchain probe did not return. Do not treat the
test coverage descriptions below as a passing test result.

The application depends on Linux/POSIX APIs. On a Linux environment with Qt 5
Widgets, CMake, and a C++17 compiler installed, run:

```sh
cmake -S . -B build-clean -DCMAKE_BUILD_TYPE=Debug
cmake --build build-clean -j"$(nproc)"
ctest --test-dir build-clean --output-on-failure
```

The CMake configuration currently defines four CTest cases.

## Application integration

`restaurant_integration_smoke` exercises the Orders → Kitchen → Billing →
Delivery → Orders workflow with seven single-dish orders. Its checks include:

- invalid menu input is rejected;
- each expected dish reaches Ready and is not cooked twice;
- bill totals match the menu catalogue, including tax;
- delivered bills are paid, and the order records receive Delivered status;
- each order has a distinct Chef process;
- measured cooking durations and stove assignments are valid;
- the Kitchen pause prevents dishes from finishing until resumed.

The test uses the real worker executable and FIFO endpoints; it has a 360-second
CTest timeout.

## Failure recovery

`restaurant_chef_failure_recovery` kills an active Chef process and checks that
the failed dish is recorded, unaffected dishes can finish, another order can
recover, a competing application instance is rejected, and FIFO cleanup
preserves pre-existing FIFOs and unrelated files.

## FIFO reliability

`restaurant_fifo_reliability` checks that an unacknowledged message remains
queued while its receiver is unavailable, is delivered after receiver
recovery, is acknowledged and deduplicated, and reports a pending-message
failure when the endpoint stops.

The application FIFO protocols are:

| FIFO | Direction | Payload |
|---|---|---|
| `/tmp/orders_fifo` | Orders → Kitchen | `order\|table\|dishes` |
| `/tmp/ready_fifo` | Kitchen → Billing | `order\|dish\|READY\|cookingSeconds` |
| `/tmp/status_fifo` | Billing → Orders | `order\|PAID\|DELIVERED` |

`FifoEndpoint` wraps payloads in acknowledged, deduplicated frames and retries
unacknowledged messages. The FIFO reliability test covers that shared transport
helper; the integration test covers the module-to-module workflow.

## Kitchen scheduling

`restaurant_kitchen_scheduler` checks SJF and Priority selection and verifies
that a second dish from an already-active order is not selected prematurely.

## xv6

The separate xv6 source tree is `xv6-riscv/`. Its build and custom syscall tests
were not rerun as part of this application/Billing review. No xv6 source files
were changed.
