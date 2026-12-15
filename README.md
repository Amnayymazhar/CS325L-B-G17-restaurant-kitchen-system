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