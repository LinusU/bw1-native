// MPEG wave decoding for QSWaveMix. This is the game's own MPEG decoder (Lionhead's mpg123 port),
// compiled into compat as well. The LHAudio module has its own copy, but it is prelinked with hidden
// visibility, so the two do not meet at link time.
#include <cstdint>
#include <cstring>
#include <vector>

#include "Lionhead/LHAudio/ver7.0/MPGAudioDecoder.cpp"

// Decodes an MPEG wave image (the whole data chunk) to interleaved 16-bit PCM. Mirrors
// LHAudioSample.cpp's decompress_mpeg: the frame loop, the decoder's own end-of-stream rules, and
// the format taken from the first frame header.
bool QMixDecodeMpeg(const uint8_t* data, DWORD bytes, WAVEFORMATEX* format, std::vector<int16_t>* pcm)
{
	if (data == NULL || bytes < 4)
	{
		return false;
	}
	// The header is read little-endian, as LHAudio does with *(unsigned long*)input; the decoder
	// byte-swaps it into MPEG order itself.
	uint32_t header = (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
	                  ((uint32_t)data[3] << 24);

	// Decoded output is at most about 12x the compressed input for any MPEG layer II/III bitrate, and the
	// loop below also stops before it could write past the end of this buffer.
	std::vector<uint8_t> output((size_t)bytes * 12, 0);
	MPGAudioDecoder* decoder = new MPGAudioDecoder;
	decoder->init(header);

	const unsigned char* in = data;
	const unsigned char* end = data + bytes;
	unsigned char*       out = output.data();
	int                  consumed = 1;
	while (decoder->initialised && in < end && consumed)
	{
		int decoded;
		consumed = 0;
		decoder->pcm_point = 0;
		decoder->inputpointer = (unsigned char*)in;
		decoder->pcm_sample = out;
		if (!decoder->read_frame(&decoder->fr))
		{
			decoder->close();
			decoded = 0;
		}
		else
		{
			decoder->do_layer2(&decoder->fr);
			consumed = (int)(decoder->inputpointer - in);
			decoded = decoder->pcm_point;
		}
		if (decoder->first_frame_bytes == 0)
		{
			decoder->first_frame_bytes = consumed;
		}
		out += decoded;
		in += consumed;
		if (end - in < decoder->get_first_frame_bytes())
		{
			if (end != in && decoder->initialised)
			{
				decoder->uninit();
			}
			break;
		}
		if (out - output.data() + MPG_MAX_FRAME_SIZE * 4 > (ptrdiff_t)output.size())
		{
			break; // never write past the buffer, even on a stream the bound did not anticipate
		}
	}
	size_t length = (size_t)(out - output.data());
	decoder->close();
	delete decoder;

	mpg_header_to_wave_format((unsigned long)header, format);
	if (length == 0 || format->wBitsPerSample != 16 || format->nChannels == 0)
	{
		return false;
	}
	pcm->resize(length / 2);
	for (size_t i = 0; i < pcm->size(); ++i)
	{
		(*pcm)[i] = (int16_t)(output[2 * i] | (output[2 * i + 1] << 8));
	}
	return true;
}
