# Qt Quick test page of an installed wasm kit (run.sh).
cmake_minimum_required(VERSION 3.21)
project(webgputest CXX)
find_package(Qt6 REQUIRED COMPONENTS GuiPrivate Quick)
qt_add_executable(webgputest app/main.cpp)
qt_add_resources(webgputest qml PREFIX / BASE app FILES app/Main.qml)
target_link_libraries(webgputest PRIVATE Qt6::GuiPrivate Qt6::Quick)
set_target_properties(webgputest PROPERTIES QT_WASM_EXTRA_EXPORTED_METHODS ENV) # run.mjs passes environment variables
