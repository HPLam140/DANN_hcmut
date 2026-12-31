using QueueHandle_t=void*;
inline void xQueueOverwrite(void*,void*){}
inline bool xQueueReceive(void*,void*,int){return false;}
constexpr bool pdTRUE=true;
