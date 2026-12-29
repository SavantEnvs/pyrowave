// Known-answer functional tests for PyroWave: an encode -> packetize -> decode round trip on a
// known picture must reproduce it within a tolerance, a truncated stream must be rejected, and
// the y4m reader must parse a known header. Prints one "PASS <name>" / "FAIL <name>" line each.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <unistd.h>

#include "vk_common.hpp"
#include "yuv4mpeg.hpp"

static int g_pass, g_fail;
static void check(bool ok, const char *name)
{
	printf("%s %s\n", ok ? "PASS" : "FAIL", name);
	ok ? g_pass++ : g_fail++;
}

static void test_y4m()
{
	char path[] = "/tmp/pyrowave-selftest-XXXXXX";
	int fd = mkstemp(path);
	std::string s = "YUV4MPEG2 W16 H8 F30:1 Ip C444 XCOLORRANGE=FULL\nFRAME\n";
	std::vector<uint8_t> px(16 * 8 * 3);
	for (size_t i = 0; i < px.size(); i++)
		px[i] = uint8_t(i * 7);
	bool wrote = write(fd, s.data(), s.size()) == ssize_t(s.size()) && write(fd, px.data(), px.size()) == ssize_t(px.size());
	close(fd);
	YUV4MPEGFile f;
	bool ok = wrote && f.open_read(path);
	check(ok && f.get_width() == 16 && f.get_height() == 8, "y4m dimensions");
	check(ok && f.get_frame_rate_num() == 30 && f.get_frame_rate_den() == 1, "y4m frame rate");
	check(ok && f.get_format() == YUV4MPEGFile::Format::YUV444P && f.is_full_range(), "y4m format and range");
	std::vector<uint8_t> out(px.size());
	check(ok && f.begin_frame() && f.read(out.data(), out.size()) && out == px, "y4m frame payload");
	check(ok && !f.begin_frame(), "y4m end of stream");
	unlink(path);
}

static const char *g_seed_dir;
static bool roundtrip(PyroWave::ChromaSubsampling chroma, const char *name)
{
	const int w = 64, h = 48;
	auto &device = g_env->dev;
	bool c420 = chroma == PyroWave::ChromaSubsampling::Chroma420;
	auto inputs = create_ycbcr_images(device, w, h, VK_FORMAT_R8_UNORM, chroma);
	PyroWave::Encoder enc;
	if (!enc.init(&device, w, h, chroma))
		{ fprintf(stderr, "roundtrip fail point 1\n"); return false; }

	int pw[3] = { w, c420 ? w / 2 : w, c420 ? w / 2 : w };
	int ph[3] = { h, c420 ? h / 2 : h, c420 ? h / 2 : h };
	std::vector<uint8_t> ref[3];
	auto cmd = device.request_command_buffer();
	for (auto &img : inputs.images)
		cmd->image_barrier(*img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, 0,
		                   VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
	for (int p = 0; p < 3; p++)
	{
		ref[p].resize(size_t(pw[p]) * ph[p]);
		for (int y = 0; y < ph[p]; y++)
			for (int x = 0; x < pw[p]; x++)
				ref[p][y * pw[p] + x] = uint8_t(40 + 3 * x + 2 * y + 30 * p);
		memcpy(cmd->update_image(*inputs.images[p]), ref[p].data(), ref[p].size());
	}
	for (auto &img : inputs.images)
		cmd->image_barrier(*img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL,
		                   VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
		                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

	const size_t rate = 64 * 48 * 3;
	Vulkan::BufferCreateInfo bi = {};
	bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	bi.size = enc.get_meta_required_size();
	bi.domain = Vulkan::BufferDomain::Device;
	auto meta = device.create_buffer(bi);
	bi.domain = Vulkan::BufferDomain::CachedHost;
	auto meta_host = device.create_buffer(bi);
	bi.size = rate + 2 * enc.get_meta_required_size();
	bi.domain = Vulkan::BufferDomain::Device;
	auto bitstream = device.create_buffer(bi);
	bi.domain = Vulkan::BufferDomain::CachedHost;
	auto payload = device.create_buffer(bi);

	PyroWave::Encoder::BitstreamBuffers buffers = {};
	buffers.meta.buffer = meta.get();
	buffers.meta.size = meta->get_create_info().size;
	buffers.bitstream.buffer = bitstream.get();
	buffers.bitstream.size = bitstream->get_create_info().size;
	buffers.target_size = rate;
	if (!enc.encode(*cmd, inputs.views, buffers))
		{ fprintf(stderr, "roundtrip fail point 2\n"); return false; }
	cmd->copy_buffer(*payload, *bitstream);
	cmd->copy_buffer(*meta_host, *meta);
	cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
	             VK_ACCESS_HOST_READ_BIT);
	Vulkan::Fence fence;
	device.submit(cmd, &fence);
	device.next_frame_context();
	fence->wait();

	auto *mp = device.map_host_buffer(*payload, Vulkan::MEMORY_ACCESS_READ_BIT);
	auto *mm = device.map_host_buffer(*meta_host, Vulkan::MEMORY_ACCESS_READ_BIT);
	std::vector<uint8_t> stream(payload->get_create_info().size);
	PyroWave::Encoder::Packet pkt = {};
	if (enc.packetize(&pkt, stream.size(), stream.data(), stream.size(), mm, mp) != 1)
		{ fprintf(stderr, "roundtrip fail point 3\n"); return false; }

	if (g_seed_dir)
	{
		// Seed generation for the fuzz_decoder corpus: config byte (64x48 = size index 1) + packet.
		std::string seed = std::string(g_seed_dir) + (c420 ? "/valid_420.bin" : "/valid_444.bin");
		if (FILE *sf = fopen(seed.c_str(), "wb"))
		{
			uint8_t cfg = uint8_t((1 << 1) | (c420 ? 0 : 1));
			fwrite(&cfg, 1, 1, sf);
			fwrite(stream.data() + pkt.offset, 1, pkt.size, sf);
			fclose(sf);
		}
	}

	PyroWave::Decoder dec;
	if (!dec.init(&device, w, h, chroma))
		{ fprintf(stderr, "roundtrip fail point 4\n"); return false; }

	// A stream cut inside a packet must be rejected (packet header claims more than is there).
	{
		PyroWave::Decoder bad;
		bad.init(&device, w, h, chroma);
		check(!bad.push_packet(stream.data() + pkt.offset, pkt.size - 3), name);
	}

	if (!dec.push_packet(stream.data() + pkt.offset, pkt.size) || !dec.decode_is_ready(false))
		{ fprintf(stderr, "roundtrip fail point 5\n"); return false; }

	auto outputs = create_ycbcr_images(device, w, h, VK_FORMAT_R8_UNORM, chroma);
	auto dcmd = device.request_command_buffer();
	for (auto &img : outputs.images)
		dcmd->image_barrier(*img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		                    VK_PIPELINE_STAGE_2_COPY_BIT, 0,
		                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
	dec.decode(*dcmd, outputs.views);
	for (auto &img : outputs.images)
		dcmd->image_barrier(*img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
		                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
	Vulkan::BufferHandle readback[3];
	for (int p = 0; p < 3; p++)
	{
		Vulkan::BufferCreateInfo ri = {};
		ri.domain = Vulkan::BufferDomain::CachedHost;
		ri.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		ri.size = size_t(pw[p]) * ph[p];
		readback[p] = device.create_buffer(ri);
		dcmd->copy_image_to_buffer(*readback[p], *outputs.images[p], 0, {},
		                           { uint32_t(pw[p]), uint32_t(ph[p]), 1 }, 0, 0,
		                           { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 });
	}
	dcmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
	              VK_ACCESS_HOST_READ_BIT);
	Vulkan::Fence f2;
	device.submit(dcmd, &f2);
	device.next_frame_context();
	f2->wait();

	int worst = 0;
	for (int p = 0; p < 3; p++)
	{
		auto *px = static_cast<const uint8_t *>(device.map_host_buffer(*readback[p], Vulkan::MEMORY_ACCESS_READ_BIT));
		for (size_t i = 0; i < ref[p].size(); i++)
		{
			int d = abs(int(px[i]) - int(ref[p][i]));
			if (d > worst)
				worst = d;
		}
	}
	printf("%s: max abs error %d\n", name, worst);
	return worst <= 3;
}

int main(int argc, char **argv)
{
	if (argc > 1)
		g_seed_dir = argv[1];
	test_y4m();
	vk_env_init();
	check(roundtrip(PyroWave::ChromaSubsampling::Chroma444, "roundtrip 4:4:4 rejects truncated packet"), "roundtrip 4:4:4 decode matches input");
	check(roundtrip(PyroWave::ChromaSubsampling::Chroma420, "roundtrip 4:2:0 rejects truncated packet"), "roundtrip 4:2:0 decode matches input");
	printf("SUMMARY pass=%d fail=%d\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
