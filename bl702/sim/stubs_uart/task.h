TaskHandle_t xTaskGetCurrentTaskHandle(void);
void vTaskDelay(TickType_t t);
TickType_t xTaskGetTickCountFromISR(void);
int eTaskGetState(TaskHandle_t h);
void vTaskNotifyGiveFromISR(TaskHandle_t h, BaseType_t *woken);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)
