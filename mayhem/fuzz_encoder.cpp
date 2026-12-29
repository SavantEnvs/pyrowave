// Fuzz harness: PyroWave::Encoder on arbitrary pixels, then the Decoder on the packets it produced.
// Input: byte 0 = config (bit 0 chroma, bits 1-3 size, bits 4-5 packet size, bits 6-7 rate),
// rest = pixel bytes, repeated to fill the planes.
#include "vk_common.hpp"

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
	vk_env_init();
	return 0;
}

static const int kSizes[8][2] = { { 32, 32 }, { 64, 48 }, { 17, 33 }, { 8, 8 },
                                  { 100, 60 }, { 33, 17 }, { 128, 64 }, { 9, 5 } };

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 2)
		return -1;
	uint8_t cfg = data[0];
	data++;
	size--;

	auto chroma = (cfg & 1) ? PyroWave::ChromaSubsampling::Chroma444 : PyroWave::ChromaSubsampling::Chroma420;
	int w = kSizes[(cfg >> 1) & 7][0];
	int h = kSizes[(cfg >> 1) & 7][1];
	static const size_t packet_sizes[4] = { 256, 1000, 4096, 1 << 20 };
	size_t packet_boundary = packet_sizes[(cfg >> 4) & 3];
	size_t rate = 64u << (((cfg >> 6) & 3) * 3); // bytes of target bitstream per frame

	auto &device = g_env->dev;

	auto inputs = create_ycbcr_images(device, w, h, VK_FORMAT_R8_UNORM, chroma);
	PyroWave::Encoder enc;
	if (!enc.init(&device, w, h, chroma))
		return -1;

	auto cmd = device.request_command_buffer();
	size_t pos = 0;
	for (auto &img : inputs.images)
	{
		cmd->image_barrier(*img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		                   0, 0, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
	}
	for (auto &img : inputs.images)
	{
		auto *dst = static_cast<uint8_t *>(cmd->update_image(*img));
		size_t n = size_t(img->get_width()) * img->get_height();
		for (size_t i = 0; i < n; i++, pos++)
			dst[i] = data[pos % size];
	}
	for (auto &img : inputs.images)
	{
		cmd->image_barrier(*img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL,
		                   VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
		                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
	}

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
	{
		device.submit_discard(cmd);
		return 0;
	}
	cmd->copy_buffer(*payload, *bitstream);
	cmd->copy_buffer(*meta_host, *meta);
	cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
	             VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
	Vulkan::Fence fence;
	device.submit(cmd, &fence);
	device.next_frame_context();
	if (fence)
		fence->wait();

	auto *mapped_payload = device.map_host_buffer(*payload, Vulkan::MEMORY_ACCESS_READ_BIT);
	auto *mapped_meta = device.map_host_buffer(*meta_host, Vulkan::MEMORY_ACCESS_READ_BIT);

	size_t payload_size = payload->get_create_info().size;
	size_t max_packets = enc.compute_num_packets(mapped_meta, packet_boundary);
	std::vector<PyroWave::Encoder::Packet> packets(max_packets);
	std::vector<uint8_t> packetized(payload_size);
	size_t num = enc.packetize(packets.data(), packet_boundary, packetized.data(), packetized.size(),
	                           mapped_meta, mapped_payload);

	PyroWave::Decoder dec;
	if (!dec.init(&device, w, h, chroma))
		return 0;
	for (size_t i = 0; i < num; i++)
	{
		if (!dec.push_packet(packetized.data() + packets[i].offset, packets[i].size))
			return 0;
	}

	if (dec.decode_is_ready(true))
	{
		auto outputs = create_ycbcr_images(device, w, h, VK_FORMAT_R8_UNORM, chroma);
		decode_and_wait(device, dec, outputs);
	}
	return 0;
}
