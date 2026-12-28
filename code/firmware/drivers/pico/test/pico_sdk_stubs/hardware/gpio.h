#ifndef HARDWARE_GPIO_H
#define HARDWARE_GPIO_H
// HOST TEST STUB
typedef unsigned int uint;
enum gpio_function_t { GPIO_FUNC_USB = 9 };
void gpio_set_function(uint gpio, gpio_function_t fn);
void gpio_pull_down(uint gpio);
#endif
