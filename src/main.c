#include <zephyr/kernel.h>

#include "lis3_api.h"





void main(void)
{

    lis3_api_starter();
  
    while (1) {
      
        k_msleep(10); 
        
    }
}