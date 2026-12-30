#import <Metal/Metal.h>
#include "fit_regression.hpp"

int main(){@autoreleasepool {
    if(!MTLCreateSystemDefaultDevice()){
        std::puts("SKIP Metal regression, no device");
        return 0;
    }
    return checkDependentFeatures("Metal");
}}
