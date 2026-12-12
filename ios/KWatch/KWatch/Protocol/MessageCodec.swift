import Foundation

enum MessageCodec {
    private static let encoder: JSONEncoder = {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.sortedKeys, .withoutEscapingSlashes]
        return encoder
    }()

    static func encode<T: Encodable>(_ value: T) throws -> Data {
        let data = try encoder.encode(value)
        guard data.count <= ChunkFramer.maxMessageBytes else {
            throw CompanionError.messageTooLarge(data.count)
        }
        return data
    }

    static func decode(_ data: Data) throws -> IncomingMessage {
        let object = try JSONSerialization.jsonObject(with: data) as? [String: Any]
        guard let object, let type = object["t"] as? String else {
            throw DecodingError.dataCorrupted(.init(codingPath: [], debugDescription: "Message has no type"))
        }
        let replyID = intValue(object["re"])
        if let ok = object["ok"] as? Bool, !ok {
            let message = object["error"] as? String ?? "The watch rejected the request."
            return .failed(type: type, replyID: replyID, message: message)
        }
        if PlannedMessage.all.contains(type) {
            return .planned(type: type, replyID: replyID)
        }

        switch type {
        case "hello":
            guard let replyID else { return .unrecognized(type: type, replyID: nil) }
            return .hello(helloInfo(object), replyID: replyID)
        case "weather.set":
            guard let replyID else { return .unrecognized(type: type, replyID: nil) }
            return .weatherAck(replyID: replyID)
        case "weather.request":
            return .weatherRequest(reason: object["reason"] as? String)
        case "settings.get", "settings.set", "settings.changed":
            guard let settings = settings(object["settings"] as? [String: Any]) else {
                return .failed(type: type, replyID: replyID, message: "The watch sent settings the app could not read.")
            }
            return .settings(settings, replyID: replyID)
        case "health.get":
            guard let replyID, let health = health(object) else {
                return .failed(type: type, replyID: replyID, message: "The watch sent a health report the app could not read.")
            }
            return .health(health, replyID: replyID)
        case "diag.get":
            guard let replyID, let diagnostics = diagnostics(object) else {
                return .failed(type: type, replyID: replyID, message: "The watch sent a diagnostic report the app could not read.")
            }
            return .diagnostics(diagnostics, replyID: replyID)
        case "status":
            guard
                let batteryObject = object["battery"] as? [String: Any],
                let percent = intValue(batteryObject["percent"]),
                let voltage = intValue(batteryObject["voltage"]),
                let charging = boolValue(batteryObject["charging"]),
                let usb = boolValue(batteryObject["usb"])
            else { return .unrecognized(type: type, replyID: nil) }
            return .status(
                BatteryStatus(percent: percent, voltageMillivolts: voltage, charging: charging, usb: usb),
                stepsToday: intValue(object["steps_today"]) ?? 0,
                uptime: intValue(object["uptime"]) ?? 0
            )
        case "battery.history":
            guard let replyID, let history = batteryHistory(object) else {
                return .failed(type: type, replyID: replyID, message: "The watch sent battery history the app could not read.")
            }
            return .batteryHistory(history, replyID: replyID)
        case "find":
            guard let replyID else { return .unrecognized(type: type, replyID: nil) }
            return .findAck(replyID: replyID)
        default:
            return .unrecognized(type: type, replyID: replyID)
        }
    }

    private static func helloInfo(_ object: [String: Any]) -> HelloInfo {
        HelloInfo(
            protocolVersion: intValue(object["protocol"]) ?? 0,
            name: object["name"] as? String ?? "K-Watch",
            device: object["device"] as? String ?? "",
            firmware: object["firmware"] as? String ?? "",
            features: object["features"] as? [String] ?? []
        )
    }

    private static func settings(_ object: [String: Any]?) -> WatchSettings? {
        guard let object else { return nil }
        guard
            let brightness = intValue(object["brightness"]),
            let screenTimeout = intValue(object["screen_timeout"]),
            let raiseToWake = boolValue(object["raise_to_wake"]),
            let tapToWake = boolValue(object["tap_to_wake"]),
            let notifyVibrate = boolValue(object["notify_vibrate"]),
            let touchFeedback = boolValue(object["touch_feedback"]),
            let clock24h = boolValue(object["clock_24h"]),
            let dnd = boolValue(object["dnd"]),
            let bluetooth = boolValue(object["bluetooth"]),
            let stepGoal = intValue(object["step_goal"])
        else { return nil }
        return WatchSettings(
            brightness: brightness,
            screenTimeout: screenTimeout,
            raiseToWake: raiseToWake,
            tapToWake: tapToWake,
            notifyVibrate: notifyVibrate,
            touchFeedback: touchFeedback,
            clock24h: clock24h,
            dnd: dnd,
            bluetooth: bluetooth,
            stepGoal: stepGoal,
            temperature: (object["temp_unit"] as? String).flatMap(TemperatureUnit.init(rawValue:)),
            wind: (object["wind_unit"] as? String).flatMap(WindUnit.init(rawValue:)),
            sleepMode: boolValue(object["sleep_mode"]),
            sleepColor: (object["sleep_color"] as? String).flatMap(SleepColor.init(rawValue:)),
            sleepSchedule: boolValue(object["sleep_schedule"]),
            sleepStart: intValue(object["sleep_start"]).map { min(24 * 60 - 1, max(0, $0)) },
            sleepEnd: intValue(object["sleep_end"]).map { min(24 * 60 - 1, max(0, $0)) }
        )
    }

    private static func health(_ object: [String: Any]) -> HealthSnapshot? {
        guard
            let date = object["date"] as? String,
            let today = intValue(object["today"]),
            let goal = intValue(object["goal"]),
            let rawDays = object["days"] as? [Any]
        else { return nil }
        return HealthSnapshot(date: date, today: today, goal: goal, days: rawDays.map(intValue))
    }

    private static func diagnostics(_ object: [String: Any]) -> Diagnostics? {
        guard
            let firmware = object["firmware"] as? String,
            let uptime = intValue(object["uptime"]),
            let time = intValue(object["time"]),
            let restart = object["restart_reason"] as? String,
            let heapFree = intValue(object["heap_free"]),
            let heapMin = intValue(object["heap_min"]),
            let psram = intValue(object["psram_free"]),
            let notifications = intValue(object["notifications"]),
            let batteryObject = object["battery"] as? [String: Any],
            let percent = intValue(batteryObject["percent"]),
            let voltage = intValue(batteryObject["voltage"]),
            let charging = boolValue(batteryObject["charging"]),
            let usb = boolValue(batteryObject["usb"])
        else { return nil }
        return Diagnostics(
            firmware: firmware,
            uptime: uptime,
            time: time,
            restartReason: restart,
            heapFree: heapFree,
            heapMin: heapMin,
            psramFree: psram,
            battery: BatteryStatus(percent: percent, voltageMillivolts: voltage, charging: charging, usb: usb),
            notifications: notifications,
            batterySamples: intValue(object["battery_samples"]) ?? 0
        )
    }

    private static func batteryHistory(_ object: [String: Any]) -> BatteryHistory? {
        guard
            let interval = intValue(object["interval_s"]),
            let rawSamples = object["samples"] as? [[String: Any]]
        else { return nil }
        var samples: [BatterySample] = []
        samples.reserveCapacity(rawSamples.count)
        for raw in rawSamples {
            guard
                let time = intValue(raw["t"]),
                let percent = intValue(raw["p"]),
                let mv = intValue(raw["mv"]),
                let charging = boolValue(raw["chg"]),
                let usb = boolValue(raw["usb"]),
                let screen = intValue(raw["screen_s"])
            else { return nil }
            samples.append(
                BatterySample(
                    time: time,
                    percent: percent,
                    voltageMillivolts: mv,
                    charging: charging,
                    usb: usb,
                    screenOnSeconds: screen,
                    ble: boolValue(raw["ble"]) ?? false,
                    powerSave: boolValue(raw["saver"]) ?? false,
                    sleepMode: boolValue(raw["sleep"]) ?? false
                )
            )
        }
        samples.sort { $0.time < $1.time }
        return BatteryHistory(intervalSeconds: interval, samples: samples)
    }

    /// cJSON sometimes prints whole numbers as integers and sometimes as `1.0`.
    /// JSON numbers arrive as NSNumber. Casting that straight to Int can yield a huge
    /// value, which is what stretched the battery chart into the millions.
    private static func intValue(_ value: Any?) -> Int? {
        // NSNumber first. `as? Int` on a JSON number can bit-cast it into the millions.
        if let number = value as? NSNumber {
            let double = number.doubleValue
            guard double.isFinite else { return nil }
            return Int(double.rounded())
        }
        if let int = value as? Int { return int }
        if let double = value as? Double, double.isFinite {
            return Int(double.rounded())
        }
        return nil
    }

    private static func boolValue(_ value: Any?) -> Bool? {
        switch value {
        case let bool as Bool:
            return bool
        case let number as NSNumber:
            return number.boolValue
        default:
            return nil
        }
    }
}
