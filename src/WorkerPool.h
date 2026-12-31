#pragma once
#include <juce_core/juce_core.h>
#include "AppFiles.h"

#if INTERSECT_WEBCLAP
/** Runs jobs at once on the calling thread: there are no others. */
class WorkerPool
{
public:
    explicit WorkerPool (int) {}

    void addJob (juce::ThreadPoolJob* job, bool deleteWhenFinished)
    {
        job->runJob();
        if (deleteWhenFinished)
            delete job;
    }

    template <typename Job>
    void addJob (Job&& job) { job(); }

    void removeAllJobs (bool, int) {}
};
#else
using WorkerPool = juce::ThreadPool;
#endif
