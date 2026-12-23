// Stand-in for libchrome's, for tests/unit/test_app_lockdown_update_engine.py.
#pragma once
#include <iostream>
#define LOG(severity) std::cerr << "\n" #severity ": "
