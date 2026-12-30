/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2025 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "MSWindowsProcess.h"
#include "MSWindowsSession.h"
#include "base/mt/Thread.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

typedef VOID(WINAPI *SendSas)(BOOL asUser);

class FileLogOutputter;

/**
 * @brief 在 Windows 上监视并控制 core 进程，必要时提权。
 */
class MSWindowsWatchdog
{
  enum class ProcessState
  {
    Idle,
    StartScheduled,
    StartPending,
    StopPending,
    Running
  };

public:
  explicit MSWindowsWatchdog(bool foreground, FileLogOutputter &fileLogOutputter);
  ~MSWindowsWatchdog();

  /**
   * @brief 启动失败时调用的观察者。
   *
   * 过去这类失败只写进日志文件，界面无从得知，只能等自己的超时后
   * 给一句笼统的「无法启动核心」。回调让守护进程能把真实原因回推给界面。
   *
   * 回调在 watchdog 的主循环线程上执行，不得阻塞。
   */
  using StartFailureCallback = std::function<void(const std::string &reason)>;

  /**
   * @brief 设置启动失败观察者；传入空回调即取消。
   */
  void setStartFailureCallback(StartFailureCallback callback);

  /**
   * @brief 启动主循环和输出循环的线程。
   */
  void startAsync();

  /**
   * @brief 设置要运行的命令，以及是否提权。
   */
  void setProcessConfig(const std::string_view &command, bool elevate);

  /**
   * @brief 停止看门狗线程，等待它们全部退出。
   */
  void stop();

  /**
   * @return 进程正在运行时返回 true。
   */
  bool isProcessRunning();

private:
  /**
   * @brief 监视进程状态，按需启动或停止进程。
   */
  void mainLoop(const void *);

  /**
   * @brief 监视进程的标准输出和错误输出，写入文件日志输出器。
   */
  void outputLoop(const void *);

  /**
   * @brief 复制指定进程的进程令牌。
   *
   * 在用户会话中启动进程时需要它；启动提权进程时，为了确保它能访问
   * 登录屏幕等安全进程，会复制已有权限的进程（如 `winlogon.exe`）的令牌。
   *
   * @param process 要复制其令牌的进程（通常是 `winlogon.exe`）。
   */
  HANDLE duplicateProcessToken(HANDLE process, LPSECURITY_ATTRIBUTES security);

  /**
   * @brief 获取用户会话的安全令牌。
   *
   * 检查 logonui.exe 是否正在运行，或 `elevatedToken` 参数是否为 true；
   * 这分别表示当前处于安全用户会话，或需要提权令牌。
   * 满足任一条件时，从 `winlogon.exe` 复制令牌。
   */
  HANDLE getUserToken(LPSECURITY_ATTRIBUTES security, bool elevatedToken);

  /**
   * @brief 启动核心进程，必要时提权。
   */
  void startProcess();

  /**
   * @brief 控制进程立即重启还是延迟启动。
   */
  ProcessState handleStartError(const std::string_view &message = "");

  /**
   * @brief 初始化标准输出和错误输出的读取管道。
   */
  void initOutputReadPipe();

  /**
   * @brief 初始化 SendSAS 函数，用于模拟 Ctrl+Alt+Del。
   */
  void initSasFunc();

  /**
   * @brief 允许其他进程调用 SendSAS 函数。
   *
   * SendSAS 发送 SAS（安全注意序列），用于模拟 Ctrl+Alt+Del。
   */
  void sasLoop(const void *);

  /**
   * @brief 将进程状态枚举转为字符串，方便记录日志。
   */
  static std::string processStateToString(ProcessState state);

  /**
   * @brief 停止所有不是由看门狗启动的核心进程。
   */
  static void shutdownExistingProcesses();

private:
  std::atomic<bool> m_running = true;
  std::unique_ptr<Thread> m_mainThread;
  std::unique_ptr<Thread> m_outputThread;
  std::unique_ptr<Thread> m_sasThread;
  HANDLE m_outputWritePipe = nullptr;
  HANDLE m_outputReadPipe = nullptr;
  bool m_elevateProcess = false;
  MSWindowsSession m_session;
  int m_startFailures = 0;
  //! 当前进程上次进入运行状态的时间。
  double m_lastStartTime = 0.0;
  FileLogOutputter &m_fileLogOutputter;
  bool m_foreground = false;
  std::wstring m_activeDesktop = {};
  std::unique_ptr<synergy::platform::MSWindowsProcess> m_process;
  std::optional<double> m_nextStartTime = std::nullopt;
  ProcessState m_processState = ProcessState::Idle;
  std::wstring m_command = {};
  // 命令或提权标志改变时递增，避免在互斥锁外等待的启动操作
  // 把更新的请求标记为正在运行。
  std::uint64_t m_configGeneration = 0;
  SendSas m_sendSasFunc = nullptr;
  std::mutex m_processStateMutex;
  StartFailureCallback m_startFailureCallback;
};
