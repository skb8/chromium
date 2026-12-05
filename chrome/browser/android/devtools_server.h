// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_ANDROID_DEVTOOLS_SERVER_H_
#define CHROME_BROWSER_ANDROID_DEVTOOLS_SERVER_H_

#include <optional>
#include <string>

#include "base/memory/weak_ptr.h"
#include "components/prefs/pref_change_registrar.h"

// This class controls Developer Tools remote debugging server.
class DevToolsServer {
 public:
  explicit DevToolsServer(const std::string& socket_name_prefix);

  DevToolsServer(const DevToolsServer&) = delete;
  DevToolsServer& operator=(const DevToolsServer&) = delete;

  ~DevToolsServer();

  // Opens linux abstract socket to be ready for remote debugging.
  void Start(bool allow_debug_permission);

  // Closes debugging socket, stops debugging.
  void Stop();

 private:
  struct LoopbackConfig {
    int port;
    std::string token;
    bool operator==(const LoopbackConfig&) const = default;
  };

  void UpdateLoopbackServer();
  void OnLoopbackSocketBound(bool success);
  void OnLoopbackSocketFactoryDestroyed();

  std::string socket_name_;
  bool is_started_;
  PrefChangeRegistrar loopback_pref_registrar_;
  std::optional<LoopbackConfig> loopback_config_;
  bool loopback_factory_alive_ = false;
  base::WeakPtrFactory<DevToolsServer> weak_factory_{this};
};

#endif  // CHROME_BROWSER_ANDROID_DEVTOOLS_SERVER_H_
