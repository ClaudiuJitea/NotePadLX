// This file is part of DSpellCheck Plug-in for Notepad++
// Copyright (C)2019 Sergey Semushin <Predelnik@gmail.com>
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.

#pragma once

#ifdef NPLX
// NPLX: upstream's TaskWrapper on concurrency::create_task (ppltasks, Windows only) and PostMessage, with the same
// interface on a std::thread and nplx::post: the action runs off the GUI thread, the callback on it, unless the
// wrapper was cancelled or destroyed meanwhile. nplx_dsc_join_tasks() waits for the running ones (at shutdown).
#include "Utility.h"
#include "common/move_only.h"

#include <atomic>
#include <functional>
#include <memory>

namespace concurrency {
class cancellation_token {
public:
  cancellation_token() = default;
  explicit cancellation_token(std::shared_ptr<std::atomic<bool>> flag) : m_flag(std::move(flag)) {}
  bool is_canceled() const { return m_flag && m_flag->load(); }
private:
  std::shared_ptr<std::atomic<bool>> m_flag;
};
class cancellation_token_source {
public:
  cancellation_token get_token() const { return cancellation_token(m_flag); }
  void cancel() { m_flag->store(true); }
private:
  std::shared_ptr<std::atomic<bool>> m_flag = std::make_shared<std::atomic<bool>>(false);
};
} // namespace concurrency

void nplx_dsc_run_task(std::function<void()> work); // nplx/TaskWrapper.cpp: on a worker thread
void nplx_dsc_post(std::function<void()> fn);       // on the GUI thread, later
void nplx_dsc_join_tasks();

class TaskWrapper {
private:
  using AliveStatusType = std::shared_ptr<concurrency::cancellation_token_source>;
  using Self = TaskWrapper;

public:
  explicit TaskWrapper(HWND target_hwnd) : m_valid(true) { static_cast<void>(target_hwnd); }
  TaskWrapper(Self &&) = default;
  Self &operator=(Self &&) = default;
  ~TaskWrapper() {
    if (m_valid.get())
      cancel();
  }
  void reset_alive_status() {
    cancel();
    m_alive_status = std::make_shared<concurrency::cancellation_token_source>();
  }
  void cancel() {
    if (m_alive_status) {
      m_alive_status->cancel();
      m_alive_status.reset();
    }
  }

  template <typename ActionType, typename GuiCallbackType>
  void do_deferred(ActionType action, GuiCallbackType gui_callback) {
    reset_alive_status();
    auto shared_action = std::make_shared<ActionType>(std::move(action));
    auto shared_callback = std::make_shared<GuiCallbackType>(std::move(gui_callback));
    std::weak_ptr<concurrency::cancellation_token_source> as = m_alive_status;
    auto ctoken = m_alive_status->get_token();
    nplx_dsc_run_task([shared_action, shared_callback, as, ctoken]() {
      auto ret = std::make_shared<decltype((*shared_action)(ctoken))>((*shared_action)(ctoken));
      if (as.expired() || ctoken.is_canceled())
        return;
      nplx_dsc_post([shared_callback, ret, as, ctoken]() {
        if (as.expired() || ctoken.is_canceled())
          return;
        (*shared_callback)(std::move(*ret));
      });
    });
  }

private:
  AliveStatusType m_alive_status;
  move_only<bool> m_valid;
};
#else

#include "Utility.h"
#include "common/move_only.h"

#include <ppltasks.h>

class CallbackData {
public:
  std::weak_ptr<void> alive_status;
  std::function<void ()> callback;
};

class TaskWrapper {
private:
  using AliveStatusType = std::shared_ptr<concurrency::cancellation_token_source>;
  using Self = TaskWrapper;

public:
  explicit TaskWrapper(HWND target_hwnd);
  TaskWrapper(Self &&) = default;
  Self &operator=(Self &&) = default;
  ~TaskWrapper();
  void reset_alive_status();
  void cancel();

  template <typename ActionType, typename GuiCallbackType>
  void do_deferred(ActionType action, GuiCallbackType gui_callback) {
    reset_alive_status();
    concurrency::create_task(
        [
          action = std::move(action),
          guiCallback = std::move(gui_callback),
          as = weaken(m_alive_status),
          ctoken = m_alive_status->get_token(),
          hwnd = m_target_hwnd
        ]() {
          auto ret = action(ctoken);
          if (as.expired() || ctoken.is_canceled())
            return;

          auto cb_data = std::make_unique<CallbackData>();
          cb_data->callback = [guiCallback = std::move(guiCallback), ret = std::move(ret)]()mutable { guiCallback(std::move(ret)); };
          cb_data->alive_status = as;
          PostMessage(hwnd,
                      get_custom_gui_message_id(CustomGuiMessage::generic_callback), reinterpret_cast<WPARAM>(cb_data.release())
                      , 0);
        });
  }

private:
  HWND m_target_hwnd = nullptr;
  AliveStatusType m_alive_status;
  move_only<bool> m_valid;
};

#endif // NPLX
