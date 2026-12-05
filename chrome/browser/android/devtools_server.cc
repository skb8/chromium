// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/android/devtools_server.h"

#include <unistd.h>

#include <memory>
#include <utility>

#include "base/android/jni_android.h"
#include "base/android/jni_string.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/strings/stringprintf.h"
#include "base/task/bind_post_task.h"
#include "chrome/browser/browser_process.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/android/devtools_auth.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/devtools_socket_factory.h"
#include "content/public/common/content_switches.h"
#include "net/base/net_errors.h"
#include "net/log/net_log_source.h"
#include "net/socket/tcp_server_socket.h"
#include "net/socket/unix_domain_server_socket_posix.h"

// Must come after all headers that specialize FromJniType() / ToJniType().
#include "chrome/android/chrome_jni_headers/DevToolsServer_jni.h"

using content::DevToolsAgentHost;

namespace {

// TL;DR: Do not change this string.
//
// Desktop Chrome relies on this format to identify debuggable apps on Android
// (see the code under chrome/browser/devtools/device).
// If this string ever changes it would not be sufficient to change the
// corresponding string on the client side. Since debugging an older version of
// Chrome for Android from a newer version of desktop Chrome is a very common
// scenario, the client code will have to be modified to recognize both the old
// and the new format.
const char kDevToolsChannelNameFormat[] = "%s_devtools_remote";

const char kTetheringSocketName[] = "chrome_devtools_tethering_%d_%d";

const int kBackLog = 4096;

// Keep in sync with DevToolsServer.LoopbackStatus in Java.
enum class LoopbackStatus { kOff, kStarting, kListening, kBindFailed };

void ReportLoopbackStatus(LoopbackStatus status) {
  Java_DevToolsServer_onLoopbackStatusChanged(
      base::android::AttachCurrentThread(), static_cast<int>(status));
}

bool AuthorizeSocketAccessWithDebugPermission(
    const net::UnixDomainServerSocket::Credentials& credentials) {
  JNIEnv* env = base::android::AttachCurrentThread();
  return Java_DevToolsServer_checkDebugPermission(env, credentials.process_id,
                                                  credentials.user_id) ||
         content::CanUserConnectToDevTools(credentials);
}

// Factory for UnixDomainServerSocket. It tries a fallback socket when
// original socket doesn't work.
class UnixDomainServerSocketFactory : public content::DevToolsSocketFactory {
 public:
  UnixDomainServerSocketFactory(
      const std::string& socket_name,
      const net::UnixDomainServerSocket::AuthCallback& auth_callback)
      : socket_name_(socket_name),
        last_tethering_socket_(0),
        auth_callback_(auth_callback) {
  }

  UnixDomainServerSocketFactory(const UnixDomainServerSocketFactory&) = delete;
  UnixDomainServerSocketFactory& operator=(
      const UnixDomainServerSocketFactory&) = delete;

 private:
  std::unique_ptr<net::ServerSocket> CreateForHttpServer() override {
    std::unique_ptr<net::UnixDomainServerSocket> socket(
        new net::UnixDomainServerSocket(auth_callback_,
                                        true /* use_abstract_namespace */));

    if (socket->BindAndListen(socket_name_, kBackLog) == net::OK)
      return std::move(socket);

    // Try a fallback socket name.
    const std::string fallback_address(
        base::StringPrintf("%s_%d", socket_name_.c_str(), getpid()));
    if (socket->BindAndListen(fallback_address, kBackLog) == net::OK)
      return std::move(socket);

    return nullptr;
  }

  std::unique_ptr<net::ServerSocket> CreateForTethering(
      std::string* name) override {
    *name = base::StringPrintf(
        kTetheringSocketName, getpid(), ++last_tethering_socket_);
    std::unique_ptr<net::UnixDomainServerSocket> socket(
        new net::UnixDomainServerSocket(auth_callback_, true));
    if (socket->BindAndListen(*name, kBackLog) != net::OK)
      return nullptr;

    return std::move(socket);
  }

  std::string socket_name_;
  int last_tethering_socket_;
  net::UnixDomainServerSocket::AuthCallback auth_callback_;
};

// Uses the same TCP listener as desktop remote debugging, fixed to IPv4
// loopback so the port selected in Settings is always the one clients use.
class LoopbackSocketFactory : public content::DevToolsSocketFactory {
 public:
  LoopbackSocketFactory(int port,
                        base::OnceCallback<void(bool)> on_bound,
                        base::OnceClosure on_destroyed)
      : port_(port),
        on_bound_(std::move(on_bound)),
        on_destroyed_(std::move(on_destroyed)) {}

  ~LoopbackSocketFactory() override {
    if (on_bound_) {
      std::move(on_bound_).Run(false);
    }
    std::move(on_destroyed_).Run();
  }

 private:
  std::unique_ptr<net::ServerSocket> CreateForHttpServer() override {
    auto socket =
        std::make_unique<net::TCPServerSocket>(nullptr, net::NetLogSource());
    const bool success = socket->ListenWithAddressAndPort("127.0.0.1", port_,
                                                          kBackLog) == net::OK;
    std::move(on_bound_).Run(success);
    return success ? std::move(socket) : nullptr;
  }

  std::unique_ptr<net::ServerSocket> CreateForTethering(std::string*) override {
    return nullptr;
  }

  const int port_;
  base::OnceCallback<void(bool)> on_bound_;
  base::OnceClosure on_destroyed_;
};

}  // namespace

DevToolsServer::DevToolsServer(const std::string& socket_name_prefix)
    : socket_name_(base::StringPrintf(kDevToolsChannelNameFormat,
                                      socket_name_prefix.c_str())),
      is_started_(false) {
  // Override the socket name if one is specified on the command line.
  const base::CommandLine& command_line =
      *base::CommandLine::ForCurrentProcess();
  if (command_line.HasSwitch(switches::kRemoteDebuggingSocketName)) {
    socket_name_ = command_line.GetSwitchValueASCII(
        switches::kRemoteDebuggingSocketName);
  }

  loopback_pref_registrar_.Init(g_browser_process->local_state());
  loopback_pref_registrar_.AddMultiple(
      {prefs::kDevToolsRemoteDebuggingAllowed, prefs::kDevToolsLoopbackEnabled,
       prefs::kDevToolsLoopbackPort, prefs::kDevToolsLoopbackToken},
      base::BindRepeating(&DevToolsServer::UpdateLoopbackServer,
                          base::Unretained(this)));
  UpdateLoopbackServer();
}

DevToolsServer::~DevToolsServer() {
  if (loopback_config_) {
    DevToolsAgentHost::StopLoopbackDebuggingServer();
  }
  Stop();
}

void DevToolsServer::UpdateLoopbackServer() {
  const PrefService* local_state = loopback_pref_registrar_.prefs();
  std::optional<LoopbackConfig> desired;
  const int port = local_state->GetInteger(prefs::kDevToolsLoopbackPort);
  if (local_state->GetBoolean(prefs::kDevToolsRemoteDebuggingAllowed) &&
      local_state->GetBoolean(prefs::kDevToolsLoopbackEnabled) &&
      port >= 1024 && port <= 65535) {
    desired = LoopbackConfig{
        port, local_state->GetString(prefs::kDevToolsLoopbackToken)};
  }
  if (desired == loopback_config_) {
    if (!desired) {
      ReportLoopbackStatus(LoopbackStatus::kOff);
    }
    return;
  }

  ReportLoopbackStatus(desired ? LoopbackStatus::kStarting
                               : LoopbackStatus::kOff);
  if (loopback_config_) {
    loopback_config_.reset();
    DevToolsAgentHost::StopLoopbackDebuggingServer();
  }
  // The HTTP handler closes its socket asynchronously. Wait for the old
  // factory's destruction before attempting to reuse the port.
  if (loopback_factory_alive_ || !desired) {
    return;
  }

  loopback_config_ = std::move(desired);
  loopback_factory_alive_ = true;
  DevToolsAgentHost::StartLoopbackDebuggingServer(
      std::make_unique<LoopbackSocketFactory>(
          loopback_config_->port,
          base::BindPostTaskToCurrentDefault(
              base::BindOnce(&DevToolsServer::OnLoopbackSocketBound,
                             weak_factory_.GetWeakPtr())),
          base::BindPostTaskToCurrentDefault(
              base::BindOnce(&DevToolsServer::OnLoopbackSocketFactoryDestroyed,
                             weak_factory_.GetWeakPtr()))),
      loopback_config_->token);
}

void DevToolsServer::OnLoopbackSocketBound(bool success) {
  if (loopback_config_) {
    ReportLoopbackStatus(success ? LoopbackStatus::kListening
                                 : LoopbackStatus::kBindFailed);
  }
}

void DevToolsServer::OnLoopbackSocketFactoryDestroyed() {
  loopback_factory_alive_ = false;
  if (!loopback_config_) {
    UpdateLoopbackServer();
  }
}

void DevToolsServer::Start(bool allow_debug_permission) {
  if (is_started_)
    return;

  net::UnixDomainServerSocket::AuthCallback auth_callback =
      allow_debug_permission
          ? base::BindRepeating(&AuthorizeSocketAccessWithDebugPermission)
          : base::BindRepeating(&content::CanUserConnectToDevTools);
  std::unique_ptr<content::DevToolsSocketFactory> factory(
      new UnixDomainServerSocketFactory(socket_name_, auth_callback));
  DevToolsAgentHost::StartRemoteDebuggingServer(
      std::move(factory),
      base::FilePath(), base::FilePath());
  is_started_ = true;
}

void DevToolsServer::Stop() {
  is_started_ = false;
  DevToolsAgentHost::StopRemoteDebuggingServer();
}

static int64_t JNI_DevToolsServer_InitRemoteDebugging(
    JNIEnv* env,
    const std::string& socket_name_prefix) {
  DevToolsServer* server = new DevToolsServer(socket_name_prefix);
  return reinterpret_cast<intptr_t>(server);
}

static void JNI_DevToolsServer_DestroyRemoteDebugging(JNIEnv* env,
                                                      int64_t server) {
  delete reinterpret_cast<DevToolsServer*>(server);
}

static void JNI_DevToolsServer_SetRemoteDebuggingEnabled(
    JNIEnv* env,
    int64_t server,
    bool enabled,
    bool allow_debug_permission) {
  DevToolsServer* devtools_server = reinterpret_cast<DevToolsServer*>(server);
  if (enabled) {
    devtools_server->Start(allow_debug_permission);
  } else {
    devtools_server->Stop();
  }
}

DEFINE_JNI(DevToolsServer)
