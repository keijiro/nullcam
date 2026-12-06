// Capture NullCam's video with AVFoundation and report frame timing.
//
// Unlike ffmpeg's avfoundation input, which keeps only the latest frame
// and silently overwrites it, this receives every frame AVFoundation
// delivers, and AVFoundation reports each frame it drops with a reason.
//
//   swiftc -O tools/capstat.swift -o build/capstat
//   build/capstat [seconds] [--log]
//
// --log prints every frame: presentation time and host arrival time (ms).

import AVFoundation
import CoreMedia
import Foundation

let args = CommandLine.arguments.dropFirst()
let seconds = args.compactMap { Double($0) }.first ?? 30
let logFrames = args.contains("--log")

final class Stats: NSObject, AVCaptureVideoDataOutputSampleBufferDelegate {
    var pts: [Double] = []
    var arrival: [Double] = []
    var drops: [String: Int] = [:]
    let start = CACurrentMediaTime()

    func captureOutput(_ output: AVCaptureOutput, didOutput sampleBuffer: CMSampleBuffer,
                       from connection: AVCaptureConnection) {
        pts.append(CMSampleBufferGetPresentationTimeStamp(sampleBuffer).seconds)
        arrival.append(CACurrentMediaTime())
    }

    func captureOutput(_ output: AVCaptureOutput, didDrop sampleBuffer: CMSampleBuffer,
                       from connection: AVCaptureConnection) {
        let reason = CMGetAttachment(sampleBuffer, key: kCMSampleBufferAttachmentKey_DroppedFrameReason,
                                     attachmentModeOut: nil) as? String ?? "unknown"
        drops[reason, default: 0] += 1
    }
}

guard let device = AVCaptureDevice.DiscoverySession(
    deviceTypes: [.external], mediaType: .video, position: .unspecified
).devices.first(where: { $0.localizedName.contains("NullCam") }) else {
    fputs("NullCam Video not found\n", stderr)
    exit(1)
}

let session = AVCaptureSession()
let input = try AVCaptureDeviceInput(device: device)
session.addInput(input)
let output = AVCaptureVideoDataOutput()
output.alwaysDiscardsLateVideoFrames = false
let stats = Stats()
let queue = DispatchQueue(label: "capstat")
output.setSampleBufferDelegate(stats, queue: queue)
session.addOutput(output)

let format = device.activeFormat
let dims = CMVideoFormatDescriptionGetDimensions(format.formatDescription)
let rate = format.videoSupportedFrameRateRanges.first?.maxFrameRate ?? 0
print("device: \(device.localizedName) \(dims.width)x\(dims.height) @ \(rate) fps, \(seconds) s")

session.startRunning()
Thread.sleep(forTimeInterval: seconds)
session.stopRunning()

queue.sync {
    let n = stats.pts.count
    guard n > 1 else {
        print("no frames")
        return
    }
    let period = rate > 0 ? 1 / rate : 1.0 / 24
    func report(_ name: String, _ t: [Double]) {
        var gaps = 0, bunched = 0
        var hist: [Int: Int] = [:]
        for i in 1..<t.count {
            let d = t[i] - t[i - 1]
            hist[Int((d * 1000).rounded()), default: 0] += 1
            if d > period * 1.5 { gaps += 1 }
            if d < period * 0.5 { bunched += 1 }
        }
        let top = hist.sorted { $0.value > $1.value }.prefix(8)
            .map { "\($0.key)ms:\($0.value)" }.joined(separator: " ")
        print("\(name): gaps(>1.5T)=\(gaps) bunched(<0.5T)=\(bunched)  intervals \(top)")
    }
    let span = stats.pts[n - 1] - stats.pts[0]
    print("frames=\(n) span=\(String(format: "%.3f", span)) s expected=\(Int((span / period).rounded()) + 1)")
    report("pts", stats.pts)
    report("arrival", stats.arrival)
    print("dropped: \(stats.drops.isEmpty ? "none" : stats.drops.map { "\($0.key)=\($0.value)" }.joined(separator: " "))")
    if logFrames {
        for i in 0..<n {
            print(String(format: "%5d %10.3f %10.3f", i, (stats.pts[i] - stats.pts[0]) * 1000,
                         (stats.arrival[i] - stats.arrival[0]) * 1000))
        }
    }
}
