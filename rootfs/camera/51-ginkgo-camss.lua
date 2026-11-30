-- WirePlumber 0.4: hide the Qualcomm CAMSS V4L2 video nodes. They only
-- deliver raw Bayer frames from one stage of the capture pipeline; the
-- cameras are offered through libcamera (software ISP) instead.
table.insert(v4l2_monitor.rules, {
  matches = {
    {
      -- known when the udev monitor creates the device (the V4L2
      -- capabilities such as api.v4l2.cap.driver only come later)
      { "device.name", "matches", "v4l2_device.platform-*.camss*" },
    },
  },
  apply_properties = {
    ["device.disabled"] = true,
  },
})
