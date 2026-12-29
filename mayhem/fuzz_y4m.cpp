// Fuzz harness: YUV4MPEGFile reader (the y4m input of pyrowave-encode / bench). CPU only.
// The reader takes a path, so the input bytes go into an anonymous memfd addressed via /proc/self/fd.
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/mman.h>
#include <string>
#include <vector>
#include "yuv4mpeg.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	int fd = memfd_create("y4m", 0);
	if (fd < 0)
		return -1;
	size_t off = 0;
	while (off < size)
	{
		ssize_t n = write(fd, data + off, size - off);
		if (n <= 0)
		{
			close(fd);
			return -1;
		}
		off += size_t(n);
	}

	{
		YUV4MPEGFile file;
		std::string path = "/proc/self/fd/" + std::to_string(fd);
		if (file.open_read(path))
		{
			(void)file.get_width();
			(void)file.get_height();
			(void)file.get_params();
			(void)file.get_frame_rate_num();
			(void)file.get_frame_rate_den();
			(void)file.is_full_range();
			(void)file.is_center_chroma();
			auto fmt = file.get_format();
			(void)YUV4MPEGFile::format_has_subsampling(fmt);
			size_t bpc = YUV4MPEGFile::format_to_bytes_per_component(fmt);

			// Read each frame the way the tools do, in plane-sized units but chunked, so a
			// huge declared picture size cannot make the harness allocate more than the file holds.
			std::vector<uint8_t> chunk(4096);
			for (int frame = 0; frame < 8 && file.begin_frame(); frame++)
			{
				size_t remaining = size_t(file.get_width()) * size_t(file.get_height()) * bpc * 3;
				bool ok = true;
				while (remaining && ok)
				{
					size_t n = remaining < chunk.size() ? remaining : chunk.size();
					ok = file.read(chunk.data(), n);
					remaining -= n;
				}
				if (!ok)
					break;
			}
			if (file.rewind())
				(void)file.begin_frame();
		}
	}
	close(fd);
	return 0;
}
