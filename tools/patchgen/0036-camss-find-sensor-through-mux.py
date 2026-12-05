#!/usr/bin/env python3
# Generates kernel/patches/0036: camss_find_sensor_pad() only followed the
# first pad of each entity. Through a video-mux (CSIPHY2 is shared by the
# front and the ultra-wide camera on ginkgo) the active input is any sink
# pad, so look for the sink pad with an enabled link.
# The streaming walk in camss-video.c also follows the first pad: past a
# video-mux (which passes s_stream on to its active input itself) it called
# s_stream on the sensor behind mux input 0 a second time (WARN in
# call_s_stream), so it stops at a mux.
# Usage: 0036-camss-find-sensor-through-mux.py <kernel tree>
import sys
p = f"{sys.argv[1]}/drivers/media/platform/qcom/camss/camss.c"
s = open(p).read()
old = """	struct media_pad *pad;

	while (1) {
		pad = &entity->pads[0];
		if (!(pad->flags & MEDIA_PAD_FL_SINK))
			return NULL;

		pad = media_pad_remote_pad_first(pad);
		if (!pad || !is_media_entity_v4l2_subdev(pad->entity))
			return NULL;
"""
new = """	struct media_pad *pad;
	unsigned int i;

	while (1) {
		/*
		 * The sink pad with an enabled link: not necessarily the first
		 * one, e.g. on a video-mux.
		 */
		pad = NULL;
		for (i = 0; i < entity->num_pads && !pad; i++)
			if (entity->pads[i].flags & MEDIA_PAD_FL_SINK)
				pad = media_pad_remote_pad_first(&entity->pads[i]);

		if (!pad || !is_media_entity_v4l2_subdev(pad->entity))
			return NULL;
"""
assert s.count(old) == 1
s = s.replace(old, new)
open(p, "w").write(s)

p = f"{sys.argv[1]}/drivers/media/platform/qcom/camss/camss-video.c"
s = open(p).read()
mux = """
		/* a video-mux starts and stops its active input itself */
		if (entity->function == MEDIA_ENT_F_VID_MUX)
			break;
"""
for old in ("""		ret = v4l2_subdev_call(subdev, video, s_stream, 1);
		if (ret < 0 && ret != -ENOIOCTLCMD)
			goto error;
""", """			dev_err(video->camss->dev, "Video pipeline stop failed: %d\\n", ret);
			return;
		}
"""):
    assert s.count(old) == 1, old
    s = s.replace(old, old + mux)
open(p, "w").write(s)
print("patched")
