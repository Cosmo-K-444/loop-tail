# tests

Core tests that run on a computer: design defaults, dynamic layer count, one full gesture, equal loop level, threshold behaviour, layering, auto record mode, every delay character and reverb type bounded, pool-full behaviour.

Build and run from the repository root:

    g++ -std=c++17 -O2 -Wall -Wextra -Icore/include core/src/engine.cpp tests/test_engine.cpp -o test_engine
    ./test_engine
