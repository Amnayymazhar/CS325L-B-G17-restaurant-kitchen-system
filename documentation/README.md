# Static Project Documentation

This folder contains the browser-based technical documentation for Restaurant Kitchen System.

Open:

```text
documentation/index.html
```

or from a graphical desktop:

```sh
xdg-open documentation/index.html
```

The documentation is static HTML/CSS/JavaScript. It does not require Node.js or a web server.

## Documentation sections

- Overview
- Architecture
- Startup and build
- Order Terminals
- Kitchen
- Billing and Delivery
- POSIX processes and workers
- Pipes and FIFOs
- Signals
- Threads and synchronization
- Scheduling algorithms
- Qt user interface
- xv6 implementation
- Troubleshooting

## Current implementation summary

The website describes the actual project in `src/` and `xv6/xv6-public-master/`.

Important current behavior:

- the Qt executable is `restaurant_system`;
- the worker executable is `restaurant_worker`;
- terminal, chef, and rider roles are real POSIX child processes;
- worker communication uses anonymous stdin/stdout pipes;
- inter-module communication uses `/tmp/orders_fifo`, `/tmp/ready_fifo`, and `/tmp/status_fifo`;
- Kitchen can run at most three chef workers and two riders may be active;
- active orders are limited by a POSIX semaphore to ten;
- Kitchen has two pthread chef workers;
- Billing has one billing pthread and a detached delivery-tracker pthread;
- Pause and Resume use real `SIGSTOP` and `SIGCONT` process-group operations;
- xv6 custom syscalls are separate from Linux and run inside the xv6 source tree.
