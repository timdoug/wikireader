TaskHandle_t xTaskGetCurrentTaskHandle(void);
void vTaskDelay(TickType_t t);
TickType_t xTaskGetTickCountFromISR(void);
int eTaskGetState(TaskHandle_t h);
