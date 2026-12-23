"""Integration guards for the layer recording lifetime hooks.

The state transitions themselves run in fg_copy_lease_test.
"""
from pathlib import Path
import unittest
import re

ROOT = Path(__file__).resolve().parents[1]


def body(path, name):
    source = (ROOT / path).read_text()
    match = re.search(r"\b" + re.escape(name) + r"\([^;{}]*\)\s*\{", source)
    if not match:
        raise AssertionError(name + " definition missing")
    start = match.end() - 1
    depth = 1
    end = start + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


class RecordingLifecycle(unittest.TestCase):
    def test_guide_reader_and_writers_share_lock(self):
        for function in ("ngx_diffuse_albedo", "ensure_guides", "guides_init_barrier"):
            self.assertIn("lock(g_guide_mu)", body("layer/ngx.cpp", function))

    def test_discard_paths_cancel_pending_uploads_and_copies(self):
        for function in ("cmd_forget", "discard_recording", "discard_recordings", "BeginCommandBuffer"):
            code = body("layer/cmd.cpp", function)
            self.assertIn("alpha_discard_recording", code)
            self.assertIn("post_discard_recording", code)
            self.assertIn("sl_discard_recording", code)

    def test_records_are_forgotten_before_the_driver_destroys(self):
        # A handle may be reused by another thread as soon as the driver has destroyed it: a record erased after that
        # is the new object's (tests/descriptor_epoch_test.cpp runs the hazard).
        cases = [("layer/tracker.cpp", f, call, forgets) for f, call, forgets in (
            ("DestroyShaderModule", "vk.DestroyShaderModule(",
             ("geo_forget_module(m)", "hair_primary_forget_module(m)", "modules.erase(m)", "module_validation.erase(m)")),
            ("DestroyPipeline", "vk.DestroyPipeline(",
             ("geo_forget_pipeline(p)", "water_forget_pipeline(p)", "hair_primary_forget_pipeline(p)", "pipelines.erase(p)")),
            ("DestroyFramebuffer", "vk.DestroyFramebuffer(", ("framebuffers.erase(fb)",)),
            ("DestroyRenderPass", "vk.DestroyRenderPass(", ("render_passes.erase(rp)",)),
            ("DestroyDescriptorUpdateTemplate", "vk.DestroyDescriptorUpdateTemplate(", ("templates.erase(t)",)),
            ("DestroyDescriptorPool", "vk.DestroyDescriptorPool(", ("descriptor_pool_reset(",)),
            ("DestroyImage", "vk.DestroyImage(", ("images.erase(img)",)),
            ("DestroyImageView", "vk.DestroyImageView(", ("views.erase(v)",)),
            ("DestroyBuffer", "vk.DestroyBuffer(", ("buffer_mem.erase(b)",)),
            ("FreeMemory", "vk.FreeMemory(", ("mapped.erase(m)",)),
            ("DestroySwapchainKHR", "sl_destroy_swapchain(", ("g_swapchains.erase(it)", "images.erase(img)")))]
        cases += [("layer/cmd.cpp", "DestroyCommandPool", "vk.DestroyCommandPool(",
                   ("omm::pool_discard(pool,true)", "discard_recordings(device,pool,true)")),
                  ("layer/cmd.cpp", "FreeCommandBuffers", "vk.FreeCommandBuffers(",
                   ("omm::command_discard(", "bvh_cmd_reset(", "cmd_forget("))]
        for path, function, call, forgets in cases:
            code = body(path, function)
            for forget in forgets:
                with self.subTest(function=function, forget=forget):
                    self.assertLess(code.index(forget), code.rindex(call))

    def test_dispatch_keys_are_read_before_the_destroy(self):
        for function in ("DestroyInstance", "DestroyDevice"):
            code = body("layer/layer.cpp", function)
            self.assertLess(code.index("dkey("), code.index("->" + function + "(" if "Instance" in function
                                                           else "vk." + function + "("))

    def test_every_creation_attempt_starts_from_our_link(self):
        # The layers below advance link->u.pLayerInfo: a retry without the reset skips them.
        reset = "link->u.pLayerInfo = next_link;"
        instance = body("layer/layer.cpp", "CreateInstance")
        self.assertEqual(len(re.findall(r"[^_\w]create\(", instance)), instance.count(reset))
        device = body("layer/layer.cpp", "CreateDevice")
        self.assertEqual(device.count("down_create("), 1)
        self.assertLess(device.index(reset), device.index("down_create("))

    def test_periodic_capture_lines_need_detailed_logging(self):
        for path, line in (("layer/geocapture.cpp", "[rt-capture] discard filter 1 frame"),
                           ("layer/omm_backend.cpp", "[omm] recorded EXT build")):
            self.assertIn('log_stats("' + line, (ROOT / path).read_text())

    def test_only_successful_submissions_publish_uploads(self):
        source = (ROOT / "layer/layer.cpp").read_text()
        for function in ("QueueSubmit", "QueueSubmit2"):
            code = body("layer/layer.cpp", function)
            self.assertIn("if (r == VK_SUCCESS) {", code)
            self.assertGreater(code.index("alpha_submit_recordings(cmds)"), code.index("VkResult r ="))
            self.assertGreater(code.index("post_submit_recordings(cmds)"), code.index("if (r == VK_SUCCESS) {"))
            self.assertGreater(code.index("core_submit_recordings(queue, cmds)"), code.index("if (r == VK_SUCCESS) {"))
            self.assertGreater(code.index("sl_note_submit(cmds)"), code.index("VkResult r ="))
        self.assertEqual(source.count("alpha_submit_recordings(cmds)"), 2)

    def test_post_secondary_snapshot_and_dispatch_without_pending_gate(self):
        execute = body("layer/cmd.cpp", "CmdExecuteCommands")
        self.assertIn("post_secondaries.push_back(sec->recording)", execute)
        submit = body("layer/cmd.cpp", "post_submit_recordings")
        self.assertIn("s->post_secondaries", submit)
        self.assertIn("rrpost_submit_recording(recording)", submit)
        self.assertIn("ngx_submit_recording(recording)", submit)
        temporal = body("layer/rrpost.cpp", "rrpost_temporal")
        self.assertNotIn(".pending", temporal)
        self.assertIn("producer.readable()", temporal)
        self.assertIn("g_temporal_active = true", temporal)
        self.assertNotIn("&g_hist_ac[0], &g_hist_eb[0]", temporal)
        allocator = body("layer/rrpost.cpp", "acquire_set")
        self.assertIn("life_before_destroy", allocator)
        self.assertIn("g_set_pages.push_back", allocator)
        self.assertIn("life_note(cmd", allocator)

    def test_core_queries_share_exact_post_discard_lifecycle(self):
        self.assertIn("core_discard_recording(recording)", body("layer/cmd.cpp", "post_discard_recording"))
        code = body("layer/cmd.cpp", "core_submit_recordings")
        self.assertIn("s->post_secondaries", code)
        self.assertIn("core_submit_recording(recording, queue, frame, seq)", code)
        host = body("layer/hotreload.cpp", "core_init")
        for name in ("completed_frame", "recording_index", "retain_recording", "release_recording", "recording_state"):
            self.assertIn("g_host." + name + " =", host)

    def test_guides_carry_transition_in_every_recording(self):
        init = body("layer/ngx.cpp", "guides_init_barrier")
        self.assertNotIn("if (!g.initialized)", init)
        self.assertNotIn("g.initialized = true", init)
        self.assertIn("VK_IMAGE_LAYOUT_UNDEFINED", init)
        self.assertIn("VK_PIPELINE_STAGE_ALL_COMMANDS_BIT", init)
        self.assertIn("guide.initialized = true", body("layer/ngx.cpp", "ngx_submit_recording"))

    def test_device_teardown_resets_upload_state(self):
        code = body("layer/alphatest.cpp", "alpha_device_destroyed")
        self.assertIn("g_dummy_init = {}; g_vt_upload = {};", code)


if __name__ == "__main__":
    unittest.main()
