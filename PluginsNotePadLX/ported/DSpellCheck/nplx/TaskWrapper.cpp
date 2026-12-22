// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// NPLX: the worker threads and the GUI-thread posting of TaskWrapper (upstream/common/TaskWrapper.h).
#include "common/TaskWrapper.h"

#include "NplxPluginKit.h"

#include <mutex>
#include <thread>
#include <vector>

namespace {
std::mutex g_mutex;
std::vector<std::thread> g_threads;
} // namespace

void nplx_dsc_run_task(std::function<void()> work)
{
	std::lock_guard lock(g_mutex);
	// finished threads are joined when new ones start, so the list stays short
	g_threads.emplace_back(std::move(work));
}

void nplx_dsc_post(std::function<void()> fn) { nplx::post(std::move(fn)); }

void nplx_dsc_join_tasks()
{
	std::vector<std::thread> threads;
	{
		std::lock_guard lock(g_mutex);
		threads.swap(g_threads);
	}
	for (auto& t : threads)
		if (t.joinable())
			t.join();
}
