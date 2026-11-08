#include "condor/version.h"
#include <iostream>

int main() {
    std::cout << "condor engine " << condor::version() << "\n";
    return 0;
}