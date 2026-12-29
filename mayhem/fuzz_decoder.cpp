// Fuzz harness: PyroWave::Decoder fed an arbitrary packet stream (the network/file bitstream
// that pyrowave-decode and pyrowave_decoder_push_packet consume).
// Input: byte 0 = config (bit 0 chroma 420/444, bits 1-3 picture size), rest = packet bytes.
#include "vk_common.hpp"

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
	vk_env_init();
	return 0;
}

static const int kSizes[8][2] = { { 32, 32 }, { 64, 48 }, { 17, 33 }, { 8, 8 },
                                  { 100, 60 }, { 33, 17 }, { 128, 64 }, { 1, 1 } };

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return -1;
	auto chroma = (data[0] & 1) ? PyroWave::ChromaSubsampling::Chroma444 : PyroWave::ChromaSubsampling::Chroma420;
	int w = kSizes[(data[0] >> 1) & 7][0];
	int h = kSizes[(data[0] >> 1) & 7][1];
	data++;
	size--;

	auto &device = g_env->dev;
	PyroWave::Decoder dec;
	if (!dec.init(&device, w, h, chroma))
		return -1;

	// push_packet() reinterprets the buffer as 32-bit-word headers: packets are word aligned by
	// construction (payload_words), so hand it a word-aligned copy like a real transport buffer.
	std::vector<uint32_t> aligned((size + 3) / 4 + 1);
	if (size)
		memcpy(aligned.data(), data, size);
	if (!dec.push_packet(aligned.data(), size))
		return 0;

	if (dec.decode_is_ready(true))
	{
		auto outputs = create_ycbcr_images(device, w, h, VK_FORMAT_R8_UNORM, chroma);
		decode_and_wait(device, dec, outputs);
	}
	return 0;
}
