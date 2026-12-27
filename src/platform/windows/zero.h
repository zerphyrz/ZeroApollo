/**
 * @file src/platform/windows/zero.h
 * @brief ZeroApollo additions for Windows: network discovery, Windows setup, controller self-test.
 */
#pragma once

// standard includes
#include <functional>
#include <memory>
#include <string>
#include <vector>

// local includes
#include "src/platform/common.h"

namespace platf::zero {
  /**
   * @brief A network the PC is connected to and that a phone or tablet could reach it on.
   */
  struct network_t {
    std::string name;  ///< Connection name shown by Windows, e.g. "Wi-Fi"
    std::string adapter;  ///< Hardware description
    std::string type;  ///< "wifi", "ethernet", "usb" or "other"
    std::string ip;  ///< IPv4 address of this PC on that network
    std::string gateway;  ///< Router or hotspot address, empty if there is none
    int mbps;  ///< Current link speed, 0 if unknown
    bool is_virtual;  ///< VPN, Hyper-V, WSL and similar adapters
  };

  /**
   * @brief List usable IPv4 networks, the most likely one for a phone or tablet first.
   */
  std::vector<network_t> networks();

  /**
   * @brief Call a function when the PC joins or leaves a network (debounced).
   * @param callback Runs on a background thread.
   * @return Handle which stops the notifications when destroyed.
   */
  std::unique_ptr<deinit_t> on_network_change(std::function<void()> callback);

  /**
   * @brief Keep the PC from sleeping while it runs on AC power, so that it stays reachable.
   */
  std::unique_ptr<deinit_t> keep_awake();

  struct gamepad_test_t {
    bool driver;  ///< The virtual gamepad driver accepted a controller
    bool xinput;  ///< Windows reported the button press of that controller to games
    std::string message;
  };

  /**
   * @brief Plug in a virtual controller, press a button and read it back the way a game does.
   */
  gamepad_test_t test_gamepad();

  /**
   * @brief Run the Windows setup script with our own (SYSTEM) rights.
   * @param action "Status" or "Repair".
   * @param output Receives the JSON text printed by the script.
   * @return true if the script ran and succeeded.
   */
  bool run_setup(const std::string &action, std::string &output);

  /**
   * @brief Publish the web UI certificate for the desktop window, which runs without admin rights.
   */
  void export_ui_certificate(const std::string &cert_file);
}  // namespace platf::zero
