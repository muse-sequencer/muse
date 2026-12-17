find_package(Qt6 6.4 REQUIRED COMPONENTS Test)

add_executable(projectarchive_tests
      projectarchive_test.cpp
      ../projectarchive.cpp
      )

target_link_libraries(projectarchive_tests
      PRIVATE
      Qt6::Core
      Qt6::Test
      )

add_test(NAME projectarchive_tests COMMAND projectarchive_tests)

qt_add_executable(projecttransfer_tests
      projecttransfer_test.cpp
      ../projecttransfer.cpp
      )

target_link_libraries(projecttransfer_tests
      PRIVATE
      Qt6::Core
      Qt6::Test
      )

add_test(NAME projecttransfer_tests COMMAND projecttransfer_tests)