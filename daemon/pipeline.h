#pragma once

#include "orchestrator.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 启动所有采集/编码/sink/stats 线程，句柄存入 o->th_xxx */
int pipeline_start(Orchestrator *o);

/* join 所有线程（调用前必须已经 set pipeline_stop=1 + bq_close） */
void pipeline_join(Orchestrator *o);

#ifdef __cplusplus
}
#endif