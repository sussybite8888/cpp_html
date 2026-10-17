// EventLoop contract tests (ARCHITECTURE.md §8.3): sequence-number
// interleaving, TaskGroup cancel/suspend, microtask enqueuer, virtual-time
// pauser, clear().
#include <atomic>
#include <chrono>
#include <thread>

#include "base/event_loop.h"
#include "base/worker_pool.h"
#include "framework/test.h"

using namespace web;

TEST(EventLoop, InterleavesSourcesBySequenceNumber) {
  EventLoop loop;
  std::vector<int> order;
  // A self-reposting networking task must not starve DOM manipulation tasks
  // posted after it: tasks run in global post order across sources.
  int reposts = 0;
  std::function<void()> network = [&] {
    order.push_back(10 + reposts);
    if (++reposts < 3) loop.postTask(TaskSource::Networking, network);
  };
  loop.postTask(TaskSource::Networking, network);
  loop.postTask(TaskSource::DOMManipulation, [&] { order.push_back(1); });
  loop.postTask(TaskSource::PostedMessage, [&] { order.push_back(2); });
  loop.runReadyTasks();
  std::vector<int> expected = {10, 1, 2, 11, 12};
  EXPECT_EQ(order, expected);
}

TEST(EventLoop, UserInteractionAndRenderingArePromoted) {
  EventLoop loop;
  std::vector<int> order;
  loop.postTask(TaskSource::DOMManipulation, [&] { order.push_back(1); });
  loop.postTask(TaskSource::Networking, [&] { order.push_back(2); });
  loop.postTask(TaskSource::Rendering, [&] { order.push_back(3); });
  loop.postTask(TaskSource::UserInteraction, [&] { order.push_back(4); });
  loop.runReadyTasks();
  std::vector<int> expected = {3, 4, 1, 2};
  EXPECT_EQ(order, expected);
}

TEST(EventLoop, DueTimersInterleaveWithTasks) {
  EventLoop loop;
  loop.setVirtualTime(true);
  std::vector<int> order;
  loop.postDelayedTask(TaskSource::Timer, 0.010, [&] { order.push_back(2); });
  loop.postDelayedTask(TaskSource::Timer, 0.005, [&] { order.push_back(1); });
  loop.advanceVirtualTime(0.02);
  // Posted after the timers became due, but before they are promoted: the
  // timers are promoted (in deadline order) when the next task is selected.
  loop.postTask(TaskSource::Networking, [&] {
    order.push_back(0);
    loop.postTask(TaskSource::Networking, [&] { order.push_back(3); });
  });
  loop.runReadyTasks();
  // The networking task was posted first, then timers were promoted with
  // later sequence numbers, then the reposted task.
  std::vector<int> expected = {0, 1, 2, 3};
  EXPECT_EQ(order, expected);
}

TEST(EventLoop, TaskGroupCancelAllDropsGroupTasks) {
  EventLoop loop;
  loop.setVirtualTime(true);
  TaskGroup group;
  std::vector<int> order;
  loop.postTask(TaskSource::DOMManipulation, [&] { order.push_back(1); }, &group);
  loop.postTask(TaskSource::DOMManipulation, [&] { order.push_back(2); });
  loop.postDelayedTask(TaskSource::Timer, 0.1, [&] { order.push_back(3); }, &group);
  loop.postRepeatingTask(TaskSource::Timer, 0.1, [&] { order.push_back(4); }, &group);
  EXPECT_EQ(loop.pendingTimerCount(), 2u);
  group.cancelAll();
  EXPECT_EQ(loop.pendingTimerCount(), 0u);
  loop.postTask(TaskSource::DOMManipulation, [&] { order.push_back(5); }, &group);  // after cancel: runs
  EXPECT_TRUE(loop.runUntilIdle(5));
  std::vector<int> expected = {2, 5};
  EXPECT_EQ(order, expected);
}

TEST(EventLoop, DestroyedTaskGroupDropsTasks) {
  EventLoop loop;
  int ran = 0;
  {
    TaskGroup group;
    loop.postTask(TaskSource::DOMManipulation, [&] { ++ran; }, &group);
  }
  EXPECT_FALSE(loop.hasPendingWork());
  loop.runReadyTasks();
  EXPECT_EQ(ran, 0);
}

TEST(EventLoop, SuspendedGroupIsParked) {
  EventLoop loop;
  TaskGroup group;
  std::vector<int> order;
  group.setSuspended(true);
  loop.postTask(TaskSource::DOMManipulation, [&] { order.push_back(1); }, &group);
  loop.postTask(TaskSource::DOMManipulation, [&] { order.push_back(2); });
  loop.runReadyTasks();
  EXPECT_EQ(order, std::vector<int>{2});
  EXPECT_FALSE(loop.hasReadyTasks());
  group.setSuspended(false);
  loop.runReadyTasks();
  std::vector<int> expected = {2, 1};
  EXPECT_EQ(order, expected);
}

TEST(EventLoop, GroupMicrotaskRunnerUsedAfterGroupTask) {
  EventLoop loop;
  TaskGroup worker;
  int workerCheckpoints = 0, loopCheckpoints = 0;
  worker.setMicrotaskRunner([&] { ++workerCheckpoints; });
  loop.setMicrotaskRunner([&] { ++loopCheckpoints; });
  loop.postTask(TaskSource::PostedMessage, [] {}, &worker);
  loop.postTask(TaskSource::PostedMessage, [] {});
  loop.runReadyTasks();
  EXPECT_EQ(workerCheckpoints, 1);
  EXPECT_EQ(loopCheckpoints, 1);
}

TEST(EventLoop, MicrotaskEnqueuerReceivesTasksInFifoOrder) {
  EventLoop loop;
  std::vector<Task> jobs;  // stands in for the QuickJS job queue
  loop.setMicrotaskEnqueuer([&](Task t) { jobs.push_back(std::move(t)); });
  loop.setMicrotaskRunner([&] {
    for (size_t i = 0; i < jobs.size(); ++i) jobs[i]();
    jobs.clear();
  });
  std::vector<int> order;
  loop.postTask(TaskSource::DOMManipulation, [&] {
    loop.queueMicrotask([&] { order.push_back(1); });
    loop.queueMicrotask([&] {
      order.push_back(2);
      loop.queueMicrotask([&] { order.push_back(4); });
    });
    loop.queueMicrotask([&] { order.push_back(3); });
  });
  loop.runReadyTasks();
  std::vector<int> expected = {1, 2, 3, 4};
  EXPECT_EQ(order, expected);
}

TEST(EventLoop, VirtualTimePausesWhileWorkInFlight) {
  EventLoop loop;
  loop.setVirtualTime(true);
  std::atomic<bool> inFlight{true};
  loop.setVirtualTimePauser([&] { return inFlight.load(); });
  std::vector<std::string> order;
  double start = loop.now();
  loop.postDelayedTask(TaskSource::Timer, 3.0, [&] { order.push_back("timer"); });
  std::thread network([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    loop.postCrossThread([&] {
      order.push_back("xhr");
      inFlight = false;
    });
  });
  EXPECT_TRUE(loop.runUntilIdle(10));
  network.join();
  std::vector<std::string> expected = {"xhr", "timer"};
  EXPECT_EQ(order, expected);
  // Virtual time advanced to the timer, not by the 50 ms of real waiting.
  EXPECT_NEAR(loop.now() - start, 3.0, 1e-6);
}

TEST(EventLoop, ClearDropsEverything) {
  EventLoop loop;
  int ran = 0;
  loop.postTask(TaskSource::DOMManipulation, [&] { ++ran; });
  loop.postDelayedTask(TaskSource::Timer, 1, [&] { ++ran; });
  loop.queueMicrotask([&] { ++ran; });
  loop.postCrossThread([&] { ++ran; });
  loop.clear();
  EXPECT_FALSE(loop.hasPendingWork());
  EXPECT_TRUE(loop.runUntilIdle(1));
  EXPECT_EQ(ran, 0);
}

TEST(EventLoop, CancelTimerRemovesPromotedTimer) {
  EventLoop loop;
  loop.setVirtualTime(true);
  int fired = 0;
  TimerId b = 0;
  loop.postDelayedTask(TaskSource::Timer, 0.1, [&] {
    ++fired;
    loop.cancelTimer(b);  // b is already due and promoted
  });
  b = loop.postDelayedTask(TaskSource::Timer, 0.1, [&] { fired += 10; });
  EXPECT_TRUE(loop.runUntilIdle(5));
  EXPECT_EQ(fired, 1);
}

TEST(EventLoop, CurrentLoop) {
  EventLoop* outer = EventLoop::current();
  {
    EventLoop loop;
    EXPECT_EQ(EventLoop::current(), &loop);
  }
  EXPECT_EQ(EventLoop::current(), outer);
}

// The contract: work runs (on a worker thread, or inline in a single-threaded build) and the reply
// runs later on the reply loop, never inside post(). Do not assume when the work itself runs.
TEST(WorkerPool, RepliesThroughCrossThread) {
  EventLoop loop;
  std::atomic<int> value{0};
  bool replied = false;
  WorkerPool::shared().post([&] { value = 42; }, loop, [&] { replied = true; });
  EXPECT_FALSE(replied);
  for (int i = 0; i < 5000 && !replied; ++i) {
    loop.runReadyTasks();
    if (!replied) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_TRUE(replied);
  EXPECT_EQ(value.load(), 42);
}
