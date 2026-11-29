#include <nms_common.h>
#include <nms_util.h>
#include <nxtask.h>
#include <testtools.h>

static void EmptyWorkload()
{
}

static void SlowWorkload()
{
   ThreadSleepMs(1000);
}

void TestThreadPool()
{
   StartTest(_T("Thread pool - create"));
   ThreadPool *p = ThreadPoolCreate(_T("TEST"), 4, 32, 0);
   AssertNotNull(p);
   EndTest();

   StartTest(_T("Thread pool - get info"));
   ThreadPoolInfo info;
   ThreadPoolGetInfo(p, &info);
   AssertEquals(info.curThreads, 4);
   AssertEquals(info.minThreads, 4);
   AssertEquals(info.maxThreads, 32);
   EndTest();

   StartTest(_T("Thread pool - low load"));
   ThreadPoolExecute(p, EmptyWorkload);
   ThreadSleepMs(500);
   ThreadPoolGetInfo(p, &info);
   AssertEquals(info.curThreads, 4);
   AssertEquals(info.activeRequests, 0);
   EndTest();

   StartTest(_T("Thread pool - high load"));
   for(int i = 0; i < 40; i++)
   {
      ThreadPoolExecute(p, SlowWorkload);
   }
   ThreadSleepMs(2000);
   ThreadPoolGetInfo(p, &info);
   AssertTrue(info.activeRequests > 0);
   AssertEquals(info.totalRequests, _ULL(41));
   AssertTrue(info.waitTimeEMA > 0);
   EndTest();

   StartTest(_T("Thread pool - background tasks"));
   SetBackgroundTaskRetentionTime(5);

   bool completed = false;
   shared_ptr<BackgroundTask> task = CreateBackgroundTask(p,
      [&completed] (BackgroundTask *task) -> bool
      {
         completed = true;
         return true;
      });
   AssertTrue(task->waitForCompletion());
   AssertTrue(completed);
   AssertTrue(task->isFinished());
   AssertFalse(task->isFailed());
   AssertEquals((int32_t)task->getState(), (int32_t)BackgroundTaskState::COMPLETED);
   uint64_t id = task->getId();
   task.reset();

   // Task with own retention time should outlive registry default
   task = CreateBackgroundTask(p, [] (BackgroundTask *task) -> bool { return true; }, _T("Long retention"), 3600);
   AssertTrue(task->waitForCompletion());
   uint64_t longRetentionId = task->getId();
   task.reset();

   AssertNotNull(GetBackgroundTask(id));
   AssertNotNull(GetBackgroundTask(longRetentionId));
   ThreadSleep(10);
   AssertNull(GetBackgroundTask(id));
   AssertNotNull(GetBackgroundTask(longRetentionId));

   completed = false;
   task = CreateBackgroundTask(p,
      [&completed] (BackgroundTask *task) -> bool
      {
         completed = true;
         return task->failure(_T("Test failure %d"), 10);
      });
   AssertTrue(task->waitForCompletion());
   AssertTrue(completed);
   AssertTrue(task->isFinished());
   AssertTrue(task->isFailed());
   AssertEquals((int32_t)task->getState(), (int32_t)BackgroundTaskState::FAILED);
   AssertEquals(task->getFailureReson(), _T("Test failure 10"));
   id = task->getId();
   task.reset();
   AssertNotNull(GetBackgroundTask(id));
   ThreadSleep(10);
   AssertNull(GetBackgroundTask(id));

   EndTest();

   StartTest(_T("Thread pool - destroy"));
   ThreadPoolDestroy(p);
   EndTest();
}

static VolatileCounter s_delayedExecutionCounter;

static void DelayedExecutionCallback()
{
   InterlockedIncrement(&s_delayedExecutionCounter);
}

const int DELAYED_EXEC_TEST_ITERATIONS = 10000;

void TestThreadPoolDelayedExecution()
{
   StartTest(_T("Thread pool - delayed execution"));
   ThreadPool *p = ThreadPoolCreate(_T("TEST2"), 64, 128, 0);

   s_delayedExecutionCounter = 0;
   for(int i = 0; i < DELAYED_EXEC_TEST_ITERATIONS; i++)
   {
      ThreadPoolScheduleRelative(p, GenerateRandomNumber(200, 700), DelayedExecutionCallback);
   }

   ThreadPoolInfo info;
   while(true)
   {
      ThreadSleepMs(10);

      ThreadPoolGetInfo(p, &info);
      if ((info.activeRequests == 0) && (info.scheduledRequests == 0))
      {
         ThreadSleepMs(10);
         break;
      }
   }

   AssertEquals(static_cast<int32_t>(InterlockedIncrement(&s_delayedExecutionCounter)), DELAYED_EXEC_TEST_ITERATIONS + 1);

   ThreadPoolGetInfo(p, &info);
   AssertEquals(info.activeRequests, 0);
   AssertEquals(info.scheduledRequests, 0);
   AssertEquals(info.totalRequests, static_cast<uint64_t>(DELAYED_EXEC_TEST_ITERATIONS));

   bool stage1 = false, stage2 = false;
   ThreadPoolScheduleRelative(p, 2000, [&stage2] () -> void { stage2 = true; });
   ThreadPoolScheduleRelative(p, 1000, [&stage1] () -> void { stage1 = true; });

   AssertFalse(stage1);
   AssertFalse(stage2);

   ThreadSleepMs(1100);
   AssertTrue(stage1);
   AssertFalse(stage2);

   ThreadSleepMs(1100);
   AssertTrue(stage1);
   AssertTrue(stage2);

   ThreadPoolDestroy(p);
   EndTest();
}

/**
 * Task that must never run (scheduled far in the future and discarded on pool destruction)
 */
static void NeverExecutedTask(const shared_ptr<int>& counter)
{
   (*counter)++;
}

void TestThreadPoolDiscardedRequests()
{
   StartTest(_T("Thread pool - discarded requests"));
   ThreadPool *p = ThreadPoolCreate(_T("TEST6"), 2, 4, 0);

   auto counter = make_shared<int>(0);
   ThreadPoolScheduleRelative(p, 3600000, NeverExecutedTask, counter);
   ThreadPoolScheduleAbsolute(p, time(nullptr) + 3600, NeverExecutedTask, counter);
   AssertEquals(static_cast<int32_t>(counter.use_count()), 3);

   ThreadPoolDestroy(p);
   AssertEquals(*counter, 0);
   AssertEquals(static_cast<int32_t>(counter.use_count()), 1);   // Wrapper data released without executing the task

   EndTest();
}

/**
 * Context for shutdown mode submission test
 */
struct ShutdownSubmitContext
{
   ThreadPool *pool;
   shared_ptr<int> counter;
   bool submitted;
};

/**
 * Task that waits for pool to enter shutdown mode and then submits more tasks
 */
static void SubmitInShutdownMode(ShutdownSubmitContext *ctx)
{
   ThreadSleepMs(500);  // ThreadPoolDestroy is called by main thread right after this task is queued
   ThreadPoolExecute(ctx->pool, NeverExecutedTask, ctx->counter);
   ThreadPoolExecuteSerialized(ctx->pool, _T("KEY"), NeverExecutedTask, ctx->counter);
   ThreadPoolScheduleRelative(ctx->pool, 3600000, NeverExecutedTask, ctx->counter);
   ctx->submitted = true;
}

void TestThreadPoolShutdownModeRequests()
{
   StartTest(_T("Thread pool - requests submitted in shutdown mode"));

   ShutdownSubmitContext ctx;
   ctx.pool = ThreadPoolCreate(_T("TEST7"), 2, 4, 0);
   ctx.counter = make_shared<int>(0);
   ctx.submitted = false;

   ThreadPoolExecute(ctx.pool, SubmitInShutdownMode, &ctx);
   ThreadPoolDestroy(ctx.pool);  // Sets shutdown mode, then waits for running task to complete

   AssertTrue(ctx.submitted);
   AssertEquals(*ctx.counter, 0);
   AssertEquals(static_cast<int32_t>(ctx.counter.use_count()), 1);   // Wrapper data released without executing the task

   EndTest();
}

static Mutex s_waitTimeTestLock1;
static Mutex s_waitTimeTestLock2;

static void CountAndMaxWaitThread(void *arg)
{
   static_cast<Mutex*>(arg)->lock();
   ThreadSleepMs(20);
   static_cast<Mutex*>(arg)->unlock();
}

void TestThreadCountAndMaxWaitTime()
{
   StartTest(_T("Thread pool - serialized count and max wait time"));
   ThreadPool *threadPool = ThreadPoolCreate(_T("MAIN"), 8, 256);

   s_waitTimeTestLock1.lock();
   s_waitTimeTestLock2.lock();

   ThreadPoolExecuteSerialized(threadPool, _T("Test1"), CountAndMaxWaitThread, &s_waitTimeTestLock1);
   ThreadPoolExecuteSerialized(threadPool, _T("Test2"), CountAndMaxWaitThread, &s_waitTimeTestLock1);
   ThreadPoolExecuteSerialized(threadPool, _T("Test1"), CountAndMaxWaitThread, &s_waitTimeTestLock1);
   ThreadPoolExecuteSerialized(threadPool, _T("Test1"), CountAndMaxWaitThread, &s_waitTimeTestLock2);

   ThreadSleepMs(100);  // yield CPU

   AssertEquals(ThreadPoolGetSerializedRequestCount(threadPool,  _T("Test1")), 2);
   AssertEquals(ThreadPoolGetSerializedRequestCount(threadPool,  _T("Test2")), 0);

   s_waitTimeTestLock1.unlock();
   ThreadSleepMs(100);
   AssertTrue(ThreadPoolGetSerializedRequestMaxWaitTime(threadPool,  _T("Test1")) >= 140);

   s_waitTimeTestLock2.unlock();
   ThreadSleepMs(200);
   AssertEquals(ThreadPoolGetSerializedRequestCount(threadPool,  _T("Test1")), 0);
   AssertEquals(ThreadPoolGetSerializedRequestCount(threadPool,  _T("Test2")), 0);
   AssertEquals(ThreadPoolGetSerializedRequestMaxWaitTime(threadPool, _T("Test1")), static_cast<uint32_t>(0));

   ThreadPoolDestroy(threadPool);
   EndTest();
}

static Mutex s_stallTestLock;

static void StalledWorkload(void *arg)
{
   static_cast<Mutex*>(arg)->lock();
   static_cast<Mutex*>(arg)->unlock();
}

/**
 * Test that a pool with all worker threads blocked inside long-running tasks and
 * a standing backlog is detected as stalled and grown. The wait-time based growth
 * trigger cannot fire here because nothing is ever dequeued while the workers are
 * blocked, so this exercises the separate stall detector.
 */
void TestThreadPoolStalledExpansion()
{
   StartTest(_T("Thread pool - stalled expansion"));

   const int minThreads = 4;
   ThreadPool *p = ThreadPoolCreate(_T("STALL"), minThreads, 32, 0);

   ThreadPoolInfo info;
   ThreadPoolGetInfo(p, &info);
   AssertEquals(info.curThreads, minThreads);

   // Block all worker threads inside a task and keep a backlog queued behind them.
   // Extra tasks beyond minThreads cannot be picked up while every worker is blocked,
   // so the queue stays non-empty and no task is ever dequeued.
   s_stallTestLock.lock();
   for(int i = 0; i < minThreads * 2; i++)
   {
      ThreadPoolExecute(p, StalledWorkload, &s_stallTestLock);
   }

   // Stall detector runs on the maintenance thread (~5 s per cycle) and grows the
   // pool after s_stalledCyclesThreshold consecutive stalled cycles (2 by default,
   // ~10 s). Wait long enough for it to trigger.
   ThreadSleepMs(20000);

   ThreadPoolGetInfo(p, &info);
   AssertTrue(info.curThreads > minThreads);

   // Release the workers and let the backlog drain.
   s_stallTestLock.unlock();
   ThreadSleepMs(500);

   ThreadPoolDestroy(p);
   EndTest();
}
