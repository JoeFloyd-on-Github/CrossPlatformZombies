#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

// Persistent worker threads for the per-step parallel updates.
// Step() used to create and join a std::thread per core twice every step; thread start-up and
// exit serialize on the OS loader lock, which made each step far slower than the work itself.
class SimWorkerPool
{
public:
    explicit SimWorkerPool(unsigned threadCount)
    {
        if (threadCount == 0) threadCount = 1;
        for (unsigned i = 0; i < threadCount; ++i)
            m_Threads.emplace_back(&SimWorkerPool::WorkerLoop, this);
    }

    ~SimWorkerPool()
    {
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_bStop = true;
        }
        m_cvWork.notify_all();
        for (auto& t : m_Threads) if (t.joinable()) t.join();
    }

    SimWorkerPool(const SimWorkerPool&) = delete;
    SimWorkerPool& operator=(const SimWorkerPool&) = delete;

    unsigned Size() const { return (unsigned)m_Threads.size(); }

    // Runs task(i) for every i in [0, taskCount) on the pool and blocks until all have finished.
    void Run(unsigned taskCount, const std::function<void(unsigned)>& task)
    {
        if (taskCount == 0) return;
        std::unique_lock<std::mutex> lock(m_Mutex);
        m_pTask = &task;
        m_TaskCount = taskCount;
        m_NextTask = 0;
        m_DoneCount = 0;
        // Wake only as many workers as there are tasks.
        if (taskCount >= m_Threads.size()) m_cvWork.notify_all();
        else for (unsigned i = 0; i < taskCount; ++i) m_cvWork.notify_one();
        m_cvDone.wait(lock, [this] { return m_DoneCount == m_TaskCount; });
        m_pTask = nullptr;
        m_TaskCount = 0;
        m_NextTask = 0;
    }

private:
    void WorkerLoop()
    {
        std::unique_lock<std::mutex> lock(m_Mutex);
        for (;;)
        {
            m_cvWork.wait(lock, [this] { return m_bStop || m_NextTask < m_TaskCount; });
            if (m_bStop) return;

            unsigned index = m_NextTask++;
            const std::function<void(unsigned)>* pTask = m_pTask;
            lock.unlock();
            (*pTask)(index);
            lock.lock();

            if (++m_DoneCount == m_TaskCount) m_cvDone.notify_one();
        }
    }

    std::vector<std::thread> m_Threads;
    std::mutex m_Mutex;
    std::condition_variable m_cvWork;
    std::condition_variable m_cvDone;
    const std::function<void(unsigned)>* m_pTask = nullptr;
    unsigned m_TaskCount = 0;
    unsigned m_NextTask = 0;
    unsigned m_DoneCount = 0;
    bool m_bStop = false;
};
