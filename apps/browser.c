#include "ui.h"

int main(void) {
    reset();
    while (key() != 27) {}
    return 0;
}
