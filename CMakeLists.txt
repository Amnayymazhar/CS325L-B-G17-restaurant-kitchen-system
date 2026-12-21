cmake_minimum_required(VERSION 3.16)
project(RestaurantKitchenSystem LANGUAGES CXX)
include(CTest)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt5 REQUIRED COMPONENTS Widgets)
find_package(Threads REQUIRED)

add_executable(restaurant_system
    src/main.cpp
    src/domain/Records.h
    src/services/RestaurantController.h
    src/services/RestaurantController.cpp
    src/services/PosixWorkerProcess.h
    src/services/PosixWorkerProcess.cpp
    src/ui/DashboardWindow.cpp
    src/ui/RestaurantWindow.h
    src/ui/components/LiveHeader.h
    src/ui/components/LiveHeader.cpp
    src/ui/components/MetricCard.h
    src/ui/components/MetricCard.cpp
    src/ui/components/UiTheme.h
    src/ui/components/UiTheme.cpp
    src/ui/panels/ExperimentPanel.h
    src/ui/panels/ExperimentPanel.cpp
    src/modules/Module1-249588/OrderTerminalModule.h
    src/modules/Module1-249588/OrderTerminalModule.cpp
    src/modules/Module1-249588/OrderTerminalOrders.cpp
    src/modules/Module1-249588/OrderTerminalWorkers.cpp
    src/modules/Module1-249588/OrderTerminalIpc.cpp
    src/modules/Module2-249575/KitchenModule.h
    src/modules/Module2-249575/KitchenModule.cpp
    src/modules/Module2-249575/KitchenCooking.cpp
    src/modules/Module2-249575/KitchenIpc.cpp
    src/modules/Module2-249575/KitchenScheduling.cpp
    src/modules/Module2-249575/KitchenWorkers.cpp
    src/modules/Module3-249578/BillingDeliveryModule.h
    src/modules/Module3-249578/BillingDeliveryModule.cpp
    src/modules/Module3-249578/BillingDeliveryBilling.cpp
    src/modules/Module3-249578/BillingDeliveryWorkers.cpp
    src/modules/Module3-249578/BillingDeliveryIpc.cpp
    src/modules/Module1-249588/ui/OrdersPanel.h
    src/modules/Module1-249588/ui/OrdersPanel.cpp
    src/modules/Module2-249575/ui/KitchenPanel.h
    src/modules/Module2-249575/ui/KitchenPanel.cpp
    src/modules/Module3-249578/ui/DeliveryPanel.h
    src/modules/Module3-249578/ui/DeliveryPanel.cpp
)

add_executable(restaurant_worker
    src/worker.cpp
)

set_target_properties(restaurant_system PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
set_target_properties(restaurant_worker PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

target_link_libraries(restaurant_system PRIVATE Qt5::Widgets Threads::Threads)

if(BUILD_TESTING)
    add_executable(restaurant_integration_smoke
        tests/integration_smoke.cpp
        src/services/RestaurantController.h
        src/services/RestaurantController.cpp
        src/services/PosixWorkerProcess.h
        src/services/PosixWorkerProcess.cpp
        src/domain/Records.h
        src/modules/Module1-249588/OrderTerminalModule.h
        src/modules/Module1-249588/OrderTerminalModule.cpp
        src/modules/Module1-249588/OrderTerminalOrders.cpp
        src/modules/Module1-249588/OrderTerminalWorkers.cpp
        src/modules/Module1-249588/OrderTerminalIpc.cpp
        src/modules/Module2-249575/KitchenModule.h
        src/modules/Module2-249575/KitchenModule.cpp
        src/modules/Module2-249575/KitchenCooking.cpp
        src/modules/Module2-249575/KitchenIpc.cpp
        src/modules/Module2-249575/KitchenScheduling.cpp
        src/modules/Module2-249575/KitchenWorkers.cpp
        src/modules/Module3-249578/BillingDeliveryModule.h
        src/modules/Module3-249578/BillingDeliveryModule.cpp
        src/modules/Module3-249578/BillingDeliveryBilling.cpp
        src/modules/Module3-249578/BillingDeliveryWorkers.cpp
        src/modules/Module3-249578/BillingDeliveryIpc.cpp
    )
    set_target_properties(restaurant_integration_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_link_libraries(restaurant_integration_smoke PRIVATE Qt5::Widgets Threads::Threads)
    add_dependencies(restaurant_integration_smoke restaurant_worker)
    add_test(NAME restaurant_integration_smoke COMMAND restaurant_integration_smoke)
    set_tests_properties(restaurant_integration_smoke PROPERTIES TIMEOUT 360)

    add_executable(restaurant_chef_failure_recovery
        tests/chef_failure_recovery.cpp
        src/services/RestaurantController.h
        src/services/RestaurantController.cpp
        src/services/PosixWorkerProcess.h
        src/services/PosixWorkerProcess.cpp
        src/domain/Records.h
        src/modules/Module1-249588/OrderTerminalModule.h
        src/modules/Module1-249588/OrderTerminalModule.cpp
        src/modules/Module1-249588/OrderTerminalOrders.cpp
        src/modules/Module1-249588/OrderTerminalWorkers.cpp
        src/modules/Module1-249588/OrderTerminalIpc.cpp
        src/modules/Module2-249575/KitchenModule.h
        src/modules/Module2-249575/KitchenModule.cpp
        src/modules/Module2-249575/KitchenCooking.cpp
        src/modules/Module2-249575/KitchenIpc.cpp
        src/modules/Module2-249575/KitchenScheduling.cpp
        src/modules/Module2-249575/KitchenWorkers.cpp
        src/modules/Module3-249578/BillingDeliveryModule.h
        src/modules/Module3-249578/BillingDeliveryModule.cpp
        src/modules/Module3-249578/BillingDeliveryBilling.cpp
        src/modules/Module3-249578/BillingDeliveryWorkers.cpp
        src/modules/Module3-249578/BillingDeliveryIpc.cpp
    )
    set_target_properties(restaurant_chef_failure_recovery PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_link_libraries(restaurant_chef_failure_recovery PRIVATE Qt5::Widgets Threads::Threads)
    add_dependencies(restaurant_chef_failure_recovery restaurant_worker)
    add_test(NAME restaurant_chef_failure_recovery COMMAND restaurant_chef_failure_recovery)
    set_tests_properties(restaurant_chef_failure_recovery PROPERTIES TIMEOUT 120)

    add_executable(restaurant_fifo_reliability tests/fifo_reliability.cpp)
    set_target_properties(restaurant_fifo_reliability PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_link_libraries(restaurant_fifo_reliability PRIVATE Qt5::Widgets Threads::Threads)
    add_test(NAME restaurant_fifo_reliability COMMAND restaurant_fifo_reliability)
    set_tests_properties(restaurant_fifo_reliability PROPERTIES TIMEOUT 30)

    add_executable(restaurant_kitchen_scheduler
        tests/kitchen_scheduler.cpp
        src/domain/Records.h
        src/modules/Module2-249575/KitchenModule.h
        src/modules/Module2-249575/KitchenModule.cpp
        src/modules/Module2-249575/KitchenCooking.cpp
        src/modules/Module2-249575/KitchenIpc.cpp
        src/modules/Module2-249575/KitchenScheduling.cpp
        src/modules/Module2-249575/KitchenWorkers.cpp
        src/services/PosixWorkerProcess.h
        src/services/PosixWorkerProcess.cpp
    )
    set_target_properties(restaurant_kitchen_scheduler PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_link_libraries(restaurant_kitchen_scheduler PRIVATE Qt5::Widgets Threads::Threads)
    add_test(NAME restaurant_kitchen_scheduler COMMAND restaurant_kitchen_scheduler)
    set_tests_properties(restaurant_kitchen_scheduler PROPERTIES TIMEOUT 10)
endif()

install(TARGETS restaurant_system restaurant_worker RUNTIME DESTINATION bin)
