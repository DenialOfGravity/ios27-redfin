#import "HMPluginInternal.h"

/* ============================================================================================================
 * The blit encoder: copy and fill, by the GPU's command processor
 * ============================================================================================================ */

@implementation HakiosMetalBlitCommandEncoder

+ (void)load
{
	hm_adopt(self, @protocol(MTLBlitCommandEncoder), "MTLBlitCommandEncoder");
}

HM_REFUSES_OUT_LOUD

- (instancetype)initWithHakiosCommandBuffer:(HakiosMetalCommandBuffer *)commandBuffer
{
	self = [super initWithCommandBuffer:commandBuffer];   /* retains the buffer; -endEncoding gives it back */
	if (self == nil) {
		return nil;
	}
	_commandBuffer = commandBuffer;
	return self;
}

- (id)device { return [_commandBuffer device]; }

/* a buffer of another device, or an object standing in for one, cannot be bound here; said by name */
static hakios_metal_buffer *
hm_buffer_of(id self, id object, const char *what)
{
	if (object == nil) {
		hm_print("refused: a blit on %s without a %s buffer\n", class_getName(object_getClass(self)), what);
		return NULL;
	}
	if (![object isKindOfClass:[HakiosMetalBuffer class]]) {
		hm_print("refused: the %s buffer is a %s, not a buffer of this device\n", what, class_getName(object_getClass(object)));
		return NULL;
	}
	[(HakiosMetalBuffer *)object hakiosBeginUseOn:((HakiosMetalBlitCommandEncoder *)self)->_commandBuffer];
	return [(HakiosMetalBuffer *)object hakiosBuffer];
}

- (void)copyFromBuffer:(id)source sourceOffset:(NSUInteger)sourceOffset toBuffer:(id)destination
     destinationOffset:(NSUInteger)destinationOffset size:(NSUInteger)size
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	hakios_metal_buffer *from = hm_buffer_of(self, source, "source");
	hakios_metal_buffer *to = hm_buffer_of(self, destination, "destination");
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];

	if (from == NULL || to == NULL) {
		hakios_metal_cb_refuse(cb, "a buffer copy named a buffer that is not this device's");
		return;
	}
	if (hakios_metal_cb_copy(cb, from, sourceOffset, to, destinationOffset, size) != 0) {
		hm_print("refused: a copy of %lu bytes: %s\n", (unsigned long)size, hakios_metal_error());   /* the buffer ends in error */
	}
}

- (void)fillBuffer:(id)buffer range:(NSRange)range value:(uint8_t)value
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	hakios_metal_buffer *target = hm_buffer_of(self, buffer, "fill");
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];

	if (target == NULL) {
		hakios_metal_cb_refuse(cb, "a fill named a buffer that is not this device's");
		return;
	}
	if (hakios_metal_cb_fill(cb, target, range.location, range.length, value) != 0) {
		hm_print("refused: a fill of %lu bytes: %s\n", (unsigned long)range.length, hakios_metal_error());
	}
}

/* Correct as nothing, and a statement about this device rather than a shortcut: a fence orders passes within a queue,
 * and this queue runs every command buffer, and every command in it, in order -- hakios-metal invalidates the GPU's
 * caches before a dispatch and flushes them after it, so what a blit wrote is what the next dispatch reads. */
- (void)updateFence:(id)fence  { (void)fence; }
- (void)waitForFence:(id)fence { (void)fence; }

/* a texture of this device, or a refusal by name (the command buffer ends in error) */
static hakios_metal_texture *
hm_blit_texture(hakios_metal_cb *cb, id object, const char *what)
{
	if (object == nil || ![object isKindOfClass:[HakiosMetalTexture class]]) {
		char why[160];

		snprintf(why, sizeof(why), "a texture copy's %s is %s, not a texture of this device", what,
			 object != nil ? class_getName(object_getClass(object)) : "nil");
		hm_print("refused: %s\n", why);
		hakios_metal_cb_refuse(cb, why);
		return NULL;
	}
	return [(HakiosMetalTexture *)object hakiosTexture];
}

/* Texture copies are hakios-metal's 2D engine (hakios_metal_cb_blit: turnip's r2d copy, one pixel format, texel for
 * texel, slice by slice). */
- (void)copyFromTexture:(id)sourceTexture sourceSlice:(NSUInteger)sourceSlice sourceLevel:(NSUInteger)sourceLevel
	   sourceOrigin:(MTLOrigin)sourceOrigin sourceSize:(MTLSize)sourceSize toTexture:(id)destinationTexture
       destinationSlice:(NSUInteger)destinationSlice destinationLevel:(NSUInteger)destinationLevel
      destinationOrigin:(MTLOrigin)destinationOrigin
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];
	hakios_metal_texture *from = hm_blit_texture(cb, sourceTexture, "source");
	hakios_metal_texture *to = from != NULL ? hm_blit_texture(cb, destinationTexture, "destination") : NULL;

	if (to == NULL) {
		return;
	}
	/* (GPU-44) SLICE is an array's layer or a cube's face; a 3D texture's planes run from the origin's z, SOURCE_SIZE.depth of
	 * them, each a 2D copy of its own (into an array they are layers, and the other way) */
	const BOOL fromPlanes = hakios_metal_texture_type(from) == MTLTextureType3D, toPlanes = hakios_metal_texture_type(to) == MTLTextureType3D;

	if ((!fromPlanes && !toPlanes && sourceSize.depth != 1) || (!fromPlanes && sourceOrigin.z != 0) || (!toPlanes && destinationOrigin.z != 0)) {
		char why[160];

		snprintf(why, sizeof(why), "a texture copy of depth %lu at z %lu into z %lu of textures that are not 3D", (unsigned long)sourceSize.depth,
			 (unsigned long)sourceOrigin.z, (unsigned long)destinationOrigin.z);
		hm_print("refused: %s\n", why);
		hakios_metal_cb_refuse(cb, why);
		return;
	}
	[(HakiosMetalTexture *)sourceTexture hmwbBlitRead:_commandBuffer];   /* (ws-hm-alib) HM_BLIT_WB */
	[(HakiosMetalTexture *)destinationTexture hmwbBlitWrite:_commandBuffer level:destinationLevel];
	for (NSUInteger z = 0; z < sourceSize.depth; z++) {
		if (hakios_metal_cb_blit_slice(cb, from, (unsigned)sourceLevel, (unsigned)(fromPlanes ? sourceOrigin.z + z : sourceSlice + z),
					       (unsigned)sourceOrigin.x, (unsigned)sourceOrigin.y, (unsigned)sourceSize.width, (unsigned)sourceSize.height, to,
					       (unsigned)destinationLevel, (unsigned)(toPlanes ? destinationOrigin.z + z : destinationSlice + z),
					       (unsigned)destinationOrigin.x, (unsigned)destinationOrigin.y, (unsigned)sourceSize.width,
					       (unsigned)sourceSize.height, 0) == 0) {
			continue;
		}
		/* the buffer ends in error; what was asked, for telling a copy of a texture onto itself from two textures that
		 * share their memory */
		hm_print("refused: a texture copy: %s (%s texture %p, level %lu, %lux%lu at (%lu, %lu), into %p level %lu at (%lu, %lu))\n",
			 hakios_metal_error(), sourceTexture == destinationTexture ? "one" : "two", (void *)sourceTexture,
			 (unsigned long)sourceLevel, (unsigned long)sourceSize.width, (unsigned long)sourceSize.height,
			 (unsigned long)sourceOrigin.x, (unsigned long)sourceOrigin.y, (void *)destinationTexture,
			 (unsigned long)destinationLevel, (unsigned long)destinationOrigin.x, (unsigned long)destinationOrigin.y);
		return;
	}
}

/* levelCount levels from sourceLevel, each whole, into the same levels from destinationLevel */
- (void)copyFromTexture:(id)sourceTexture sourceSlice:(NSUInteger)sourceSlice sourceLevel:(NSUInteger)sourceLevel
	      toTexture:(id)destinationTexture destinationSlice:(NSUInteger)destinationSlice
       destinationLevel:(NSUInteger)destinationLevel sliceCount:(NSUInteger)sliceCount levelCount:(NSUInteger)levelCount
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	const NSUInteger depth = [sourceTexture textureType] == MTLTextureType3D ? [sourceTexture depth] : 1;

	for (NSUInteger z = 0; z < sliceCount; z++) {
		for (NSUInteger l = 0; l < levelCount; l++) {
			NSUInteger w = [sourceTexture width] >> (sourceLevel + l), h = [sourceTexture height] >> (sourceLevel + l), d = depth >> (sourceLevel + l);

			[self copyFromTexture:sourceTexture sourceSlice:sourceSlice + z sourceLevel:sourceLevel + l sourceOrigin:MTLOriginMake(0, 0, 0)
				   sourceSize:MTLSizeMake(w ? w : 1, h ? h : 1, d ? d : 1) toTexture:destinationTexture
			     destinationSlice:destinationSlice + z destinationLevel:destinationLevel + l destinationOrigin:MTLOriginMake(0, 0, 0)];
		}
	}
}

/* every slice and level, each whole: the two textures of one size, slice and level count (Metal's own rule for this form) */
- (void)copyFromTexture:(id)sourceTexture toTexture:(id)destinationTexture
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	NSUInteger levels = MIN([sourceTexture mipmapLevelCount], [destinationTexture mipmapLevelCount]);

	const MTLTextureType type = [sourceTexture textureType];
	const NSUInteger slices = [sourceTexture arrayLength] * (type == MTLTextureTypeCube || type == MTLTextureTypeCubeArray ? 6 : 1);

	[self copyFromTexture:sourceTexture sourceSlice:0 sourceLevel:0 toTexture:destinationTexture destinationSlice:0 destinationLevel:0
		   sliceCount:slices levelCount:levels];
}

/* each level from the one above, halved with linear filtering (hakios_metal_cb_generate_mipmaps) */
- (void)generateMipmapsForTexture:(id)texture
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];
	hakios_metal_texture *t = hm_blit_texture(cb, texture, "texture");

	if (t != NULL) {   /* (ws-hm-alib) HM_BLIT_WB: level 0 is read; the levels written are none of a surface's */
		[(HakiosMetalTexture *)texture hmwbBlitRead:_commandBuffer];
	}
	if (t != NULL && hakios_metal_cb_generate_mipmaps(cb, t) != 0) {
		hm_print("refused: generateMipmaps of a %lux%lu texture of %lu levels: %s\n", (unsigned long)[texture width],
			 (unsigned long)[texture height], (unsigned long)[texture mipmapLevelCount], hakios_metal_error());
	}
}

/* Buffer-texture copies go through the 2D engine too: the buffer's rows are a texture of the other side's format over the
 * same memory (hakios_metal_texture_new_buffer), and that texture is blitted. The GPU takes such rows only at a pitch and
 * a start that are multiples of 64 bytes; rows that are not are first copied, one GPU copy per row in the same command
 * buffer, through a staging buffer laid out that way -- sokol-gfx uploads a 320-byte-wide picture from wherever its
 * staging ring puts it. The command buffer keeps every buffer and texture it names, so the handles go at once. */
static hakios_metal_texture *
hm_rows_texture(HakiosMetalBlitCommandEncoder *self, hakios_metal_cb *cb, hakios_metal_buffer *buffer, uint64_t offset,
		uint64_t bytesPerRow, hakios_metal_texture *like, MTLSize size, hakios_metal_buffer **staging, uint64_t *stagedPitch)
{
	hakios_metal_texture *rows;

	*staging = NULL;
	*stagedPitch = bytesPerRow;
	if (offset % 64 != 0 || bytesPerRow % 64 != 0) {
		*stagedPitch = (bytesPerRow + 63) & ~(uint64_t)63;
		*staging = hakios_metal_buffer_new([(HakiosMetalDevice *)[self device] hakiosDevice], *stagedPitch * size.height);
		if (*staging == NULL) {
			return NULL;
		}
		offset = 0;
	}
	rows = hakios_metal_texture_new_buffer(*staging != NULL ? *staging : buffer, MTLTextureType2D, hakios_metal_texture_format(like),
					       (unsigned)size.width, (unsigned)size.height, 1 | 2 | 4, offset, *stagedPitch);
	(void)cb;
	return rows;
}

/* (GPU-44) one image of a buffer's rows into slice SLICE of TO's LEVEL: NO when the rows could not be made a texture (the
 * caller says what then); a copy the core refused has failed the command buffer already */
static BOOL
hm_rows_in(HakiosMetalBlitCommandEncoder *self, hakios_metal_cb *cb, hakios_metal_buffer *from, uint64_t offset, uint64_t bytesPerRow, MTLSize size,
	   hakios_metal_texture *to, NSUInteger level, NSUInteger slice, MTLOrigin origin)
{
	hakios_metal_buffer *staging;
	uint64_t pitch;
	int failed = 0;
	hakios_metal_texture *rows = hm_rows_texture(self, cb, from, offset, bytesPerRow, to, size, &staging, &pitch);

	if (rows == NULL) {
		hm_print("refused: a buffer-to-texture copy of %lux%lu from offset %llu, %llu bytes a row: %s\n", (unsigned long)size.width,
			 (unsigned long)size.height, (unsigned long long)offset, (unsigned long long)bytesPerRow, hakios_metal_error());
		if (staging != NULL) hakios_metal_buffer_free(staging);
		return NO;
	}
	if (staging != NULL) {
		uint64_t length = hakios_metal_buffer_length(from);

		for (NSUInteger y = 0; y < size.height && !failed; y++) {
			uint64_t at = offset + (uint64_t)y * bytesPerRow;
			uint64_t n = at < length ? MIN(bytesPerRow, length - at) : 0;   /* the last row may end early */

			failed = hakios_metal_cb_copy(cb, from, at, staging, (uint64_t)y * pitch, n) != 0;
		}
	}
	if (!failed) {
		failed = hakios_metal_cb_blit_slice(cb, rows, 0, 0, 0, 0, (unsigned)size.width, (unsigned)size.height, to, (unsigned)level, (unsigned)slice,
						    (unsigned)origin.x, (unsigned)origin.y, (unsigned)size.width, (unsigned)size.height, 0) != 0;
	}
	if (failed) {
		hm_print("refused: a buffer-to-texture copy of %lux%lu into slice %lu: %s\n", (unsigned long)size.width, (unsigned long)size.height,
			 (unsigned long)slice, hakios_metal_error());   /* the buffer ends in error */
	}
	hakios_metal_texture_free(rows);
	if (staging != NULL) hakios_metal_buffer_free(staging);
	return YES;
}

/* ...and the other way: slice SLICE of FROM's LEVEL into a buffer's rows */
static BOOL
hm_rows_out(HakiosMetalBlitCommandEncoder *self, hakios_metal_cb *cb, hakios_metal_texture *from, NSUInteger level, NSUInteger slice, MTLOrigin origin,
	    MTLSize size, hakios_metal_buffer *to, uint64_t offset, uint64_t bytesPerRow)
{
	hakios_metal_buffer *staging;
	uint64_t pitch;
	int failed;
	hakios_metal_texture *rows = hm_rows_texture(self, cb, to, offset, bytesPerRow, from, size, &staging, &pitch);

	if (rows == NULL) {
		hm_print("refused: a texture-to-buffer copy of %lux%lu to offset %llu, %llu bytes a row: %s\n", (unsigned long)size.width,
			 (unsigned long)size.height, (unsigned long long)offset, (unsigned long long)bytesPerRow, hakios_metal_error());
		if (staging != NULL) hakios_metal_buffer_free(staging);
		return NO;
	}
	failed = hakios_metal_cb_blit_slice(cb, from, (unsigned)level, (unsigned)slice, (unsigned)origin.x, (unsigned)origin.y, (unsigned)size.width,
					    (unsigned)size.height, rows, 0, 0, 0, 0, (unsigned)size.width, (unsigned)size.height, 0) != 0;
	if (staging != NULL) {
		uint64_t length = hakios_metal_buffer_length(to);

		/* only the row's own bytes: what lies between rows in the destination is the caller's and is not written */
		uint64_t rowBytes = (uint64_t)hakios_metal_texture_bytes_per_pixel(from) * size.width;

		for (NSUInteger y = 0; y < size.height && !failed; y++) {
			uint64_t at = offset + (uint64_t)y * bytesPerRow;
			uint64_t n = at < length ? MIN(MIN(rowBytes, bytesPerRow), length - at) : 0;

			failed = hakios_metal_cb_copy(cb, staging, (uint64_t)y * pitch, to, at, n) != 0;
		}
	}
	if (failed) {
		hm_print("refused: a texture-to-buffer copy of %lux%lu from slice %lu: %s\n", (unsigned long)size.width, (unsigned long)size.height,
			 (unsigned long)slice, hakios_metal_error());
	}
	hakios_metal_texture_free(rows);
	if (staging != NULL) hakios_metal_buffer_free(staging);
	return YES;
}

/* the same copy with blit options: MTLBlitOptionNone is the copy above; the others (a depth or stencil plane of a
 * combined format, PVRTC rows) are layouts this device does not have, refused by name */
- (void)copyFromBuffer:(id)sourceBuffer sourceOffset:(NSUInteger)sourceOffset sourceBytesPerRow:(NSUInteger)sourceBytesPerRow
   sourceBytesPerImage:(NSUInteger)sourceBytesPerImage sourceSize:(MTLSize)sourceSize toTexture:(id)destinationTexture
      destinationSlice:(NSUInteger)destinationSlice destinationLevel:(NSUInteger)destinationLevel
     destinationOrigin:(MTLOrigin)destinationOrigin options:(MTLBlitOption)options
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	if (options != MTLBlitOptionNone) {
		char why[120];

		snprintf(why, sizeof(why), "a buffer-to-texture copy with blit options %#lx: only MTLBlitOptionNone is served", (unsigned long)options);
		hm_print("refused: %s\n", why);
		hakios_metal_cb_refuse([_commandBuffer hakiosCommandBuffer], why);
		return;
	}
	[self copyFromBuffer:sourceBuffer sourceOffset:sourceOffset sourceBytesPerRow:sourceBytesPerRow sourceBytesPerImage:sourceBytesPerImage
		  sourceSize:sourceSize toTexture:destinationTexture destinationSlice:destinationSlice destinationLevel:destinationLevel
	   destinationOrigin:destinationOrigin];
}

- (void)copyFromBuffer:(id)sourceBuffer sourceOffset:(NSUInteger)sourceOffset sourceBytesPerRow:(NSUInteger)sourceBytesPerRow
   sourceBytesPerImage:(NSUInteger)sourceBytesPerImage sourceSize:(MTLSize)sourceSize toTexture:(id)destinationTexture
      destinationSlice:(NSUInteger)destinationSlice destinationLevel:(NSUInteger)destinationLevel
     destinationOrigin:(MTLOrigin)destinationOrigin
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];
	hakios_metal_buffer *from = hm_buffer_of(self, sourceBuffer, "source");
	hakios_metal_texture *to = from != NULL ? hm_blit_texture(cb, destinationTexture, "destination") : NULL;

	if (from == NULL) {
		hakios_metal_cb_refuse(cb, "a buffer-to-texture copy named a buffer that is not this device's");
		return;
	}
	if (to == NULL) {
		return;
	}
	[(HakiosMetalTexture *)destinationTexture hmwbBlitWrite:_commandBuffer level:destinationLevel];   /* (ws-hm-alib) HM_BLIT_WB */
	/* a layer of an array or cube, or planes of a 3D texture: the processor copies them out of the buffer's shared memory
	 * when the copy is encoded, as for block formats below -- the 2D copy writes one 2D image, and Resident Evil 4 fills
	 * its 64-layer and 3D tables so */
	if ((destinationSlice != 0 || destinationOrigin.z != 0 || sourceSize.depth != 1 ||
	     hm_layered(hakios_metal_texture_type(to)) || hakios_metal_texture_type(to) == MTLTextureType3D) &&
	    sourceSize.width != 0 && sourceSize.height != 0 && sourceSize.depth != 0) {
		const uint8_t *base = hakios_metal_buffer_contents(from);
		const BOOL planes = hakios_metal_texture_type(to) == MTLTextureType3D;
		const unsigned format = hakios_metal_texture_format(to);

		/* (GPU-44) a plain format (not a block one, nor an XR one, whose layers the core does not copy) goes through the GPU, image by image, as a 2D texture's does: in order with what the
		 * commands before it write into the buffer */
		if ((format < 130 || format > 236) && (format < 550 || format > 555) && (planes || sourceSize.depth == 1)) {
			BOOL done = YES;

			for (NSUInteger z = 0; z < sourceSize.depth && done; z++) {
				done = hm_rows_in(self, cb, from, sourceOffset + (uint64_t)z * sourceBytesPerImage, sourceBytesPerRow, sourceSize, to,
						  destinationLevel, planes ? destinationOrigin.z + z : destinationSlice, destinationOrigin);
			}
			if (done) return;
		}
		/* (upstream d7170b7f) check source bytes against the buffer before reading */
		if (base == NULL || (!planes && sourceSize.depth != 1) ||
		    hakios_metal_buffer_holds_region(from, sourceOffset, to, (unsigned)sourceSize.width, (unsigned)sourceSize.height,
						     (unsigned)sourceSize.depth, sourceBytesPerRow, sourceBytesPerImage) != 0 ||
		    hakios_metal_texture_replace_3d(to, (unsigned)destinationLevel, (unsigned)destinationOrigin.x, (unsigned)destinationOrigin.y,
						    (unsigned)(planes ? destinationOrigin.z : destinationSlice), (unsigned)sourceSize.width,
						    (unsigned)sourceSize.height, (unsigned)sourceSize.depth, base + sourceOffset, sourceBytesPerRow,
						    sourceBytesPerImage) != 0) {
			char why[200];

			snprintf(why, sizeof(why), "a buffer-to-texture copy of %lux%lux%lu into slice %lu at z %lu: %s", (unsigned long)sourceSize.width,
				 (unsigned long)sourceSize.height, (unsigned long)sourceSize.depth, (unsigned long)destinationSlice,
				 (unsigned long)destinationOrigin.z, base == NULL ? "the buffer is mapped nowhere" :
				 (!planes && sourceSize.depth != 1) ? "several slices in one copy are not served" : hakios_metal_error());
			hm_print("refused: %s\n", why);
			hakios_metal_cb_refuse(cb, why);
		}
		return;
	}
	if (sourceSize.width == 0 || sourceSize.height == 0) {
		char why[160];

		snprintf(why, sizeof(why), "a buffer-to-texture copy of %lux%lux%lu into slice %lu at z %lu: one slice, depth 1 and a size are served",
			 (unsigned long)sourceSize.width, (unsigned long)sourceSize.height, (unsigned long)sourceSize.depth,
			 (unsigned long)destinationSlice, (unsigned long)destinationOrigin.z);
		hm_print("refused: %s\n", why);
		hakios_metal_cb_refuse(cb, why);
		return;
	}
	/* A block-compressed format (BC 130-143, PVRTC 160-167, ETC2/EAC 170-183, ASTC 186-236): the 2D engine copies texels,
	 * and a buffer's rows of blocks are no texture it can read, so the blocks are copied by the processor out of the
	 * buffer's memory, which it shares with the GPU -- PVRTC decoded to the RGBA8 its texture holds -- when the copy is
	 * encoded, not when it runs: what an engine wrote into its staging buffer before encoding the upload, as engines do.
	 * Resident Evil 4 loads its ASTC and ETC2 textures so, and drew its missing-texture magenta while these were refused. */
	{
		const unsigned format = hakios_metal_texture_format(to);

		if (format >= 130 && format <= 236) {
			const uint8_t *base = hakios_metal_buffer_contents(from);

			if (base == NULL || hakios_metal_buffer_holds_region(from, sourceOffset, to, (unsigned)sourceSize.width,
									     (unsigned)sourceSize.height, 0, sourceBytesPerRow, 0) != 0 ||
			    hakios_metal_texture_replace_level(to, (unsigned)destinationLevel, (unsigned)destinationOrigin.x,
									       (unsigned)destinationOrigin.y, (unsigned)sourceSize.width,
									       (unsigned)sourceSize.height, base + sourceOffset, sourceBytesPerRow) != 0) {
				hm_print("refused: a buffer-to-texture copy of %lux%lu at (%lu, %lu) into block format %u: %s\n", (unsigned long)sourceSize.width,
					 (unsigned long)sourceSize.height, (unsigned long)destinationOrigin.x, (unsigned long)destinationOrigin.y, format,
					 base == NULL ? "the buffer is mapped nowhere" : hakios_metal_error());
				hakios_metal_cb_refuse(cb, "a buffer-to-texture copy into a block-compressed texture");
			}
			return;
		}
	}
	if (!hm_rows_in(self, cb, from, sourceOffset, sourceBytesPerRow, sourceSize, to, destinationLevel, 0, destinationOrigin)) {
		hakios_metal_cb_refuse(cb, "a buffer-to-texture copy's rows could not be made a texture");
	}
}

- (void)copyFromTexture:(id)sourceTexture sourceSlice:(NSUInteger)sourceSlice sourceLevel:(NSUInteger)sourceLevel
	   sourceOrigin:(MTLOrigin)sourceOrigin sourceSize:(MTLSize)sourceSize toBuffer:(id)destinationBuffer
      destinationOffset:(NSUInteger)destinationOffset destinationBytesPerRow:(NSUInteger)destinationBytesPerRow
    destinationBytesPerImage:(NSUInteger)destinationBytesPerImage
{
	HMT(HMT_BLIT, _commandBuffer);   /* (redfin hm-trace) */
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];
	hakios_metal_texture *from = hm_blit_texture(cb, sourceTexture, "source");
	hakios_metal_buffer *to = from != NULL ? hm_buffer_of(self, destinationBuffer, "destination") : NULL;

	if (from == NULL) {
		return;
	}
	[(HakiosMetalTexture *)sourceTexture hmwbBlitRead:_commandBuffer];   /* (ws-hm-alib) HM_BLIT_WB */
	if (to == NULL) {
		hakios_metal_cb_refuse(cb, "a texture-to-buffer copy named a buffer that is not this device's");
		return;
	}
	/* (GPU-44) a layer or face is SOURCE_SLICE, a 3D texture's planes run from the origin's z, each an image further on in the
	 * buffer; the core refuses one past the texture's */
	const BOOL planes = hakios_metal_texture_type(from) == MTLTextureType3D;

	if (sourceSize.width == 0 || sourceSize.height == 0 || sourceSize.depth == 0 || (!planes && (sourceSize.depth != 1 || sourceOrigin.z != 0))) {
		char why[160];

		snprintf(why, sizeof(why), "a texture-to-buffer copy of %lux%lux%lu from slice %lu at z %lu: a size, and depth 1 but for a 3D texture",
			 (unsigned long)sourceSize.width, (unsigned long)sourceSize.height, (unsigned long)sourceSize.depth,
			 (unsigned long)sourceSlice, (unsigned long)sourceOrigin.z);
		hm_print("refused: %s\n", why);
		hakios_metal_cb_refuse(cb, why);
		return;
	}
	for (NSUInteger z = 0; z < sourceSize.depth; z++) {
		if (!hm_rows_out(self, cb, from, sourceLevel, planes ? sourceOrigin.z + z : sourceSlice, sourceOrigin, sourceSize, to,
				 destinationOffset + (uint64_t)z * destinationBytesPerImage, destinationBytesPerRow)) {
			hakios_metal_cb_refuse(cb, "a texture-to-buffer copy's rows could not be made a texture");
			return;
		}
	}
}

/* indirect command buffers: every one of those selectors is declared by <MTLBlitCommandEncoder>, so each is refused
 * through -forwardInvocation: with its name and its caller */

/* the base class retains the command buffer in its initialiser and releases it only here; its -dealloc aborts on an
 * encoder released without this */
- (void)endEncoding
{
	HMT(HMT_PASS, _commandBuffer);   /* (redfin hm-trace) */
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		hakios_metal_framecap_cb_event([_commandBuffer hakiosCommandBuffer], 15, 0, 0, 0, 0, NULL, NULL, NULL, NULL, 0);
	}
	hm_perf_end([_commandBuffer hakiosCommandBuffer], self);   /* (ws-hm-perf) HM_PERF */
	[super endEncoding];
}

@end

/* ============================================================================================================
 * The compute encoder: bindings and dispatches, each dispatch recorded into hakios-metal's command buffer
 * ============================================================================================================ */

@implementation HakiosMetalComputeCommandEncoder

+ (void)load
{
	hm_adopt(self, @protocol(MTLComputeCommandEncoder), "MTLComputeCommandEncoder");
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)sel
{
	NSMethodSignature *s = [super methodSignatureForSelector:sel];

	return s != nil ? s : hm_signature([self class], sel);
}

/* A refused binding (a function table, a stage-in region, an acceleration structure ...) is remembered, and the next
 * dispatch is FAILED by it: a kernel run without one of its inputs computes something, and that something would look
 * like a result. Textures and samplers no longer come this way: they have methods below. */
- (void)forwardInvocation:(NSInvocation *)invocation
{
	hm_forward(self, invocation);
	if (_refused[0] == '\0') {
		snprintf(_refused, sizeof(_refused), "-%s was refused on this encoder", sel_getName([invocation selector]));
	}
}

- (void)doesNotRecognizeSelector:(SEL)sel
{
	hm_refusal(self, sel, "is declared by no protocol in this process and implemented by nothing in its class chain; it raises");
	[super doesNotRecognizeSelector:sel];
}

- (instancetype)initWithHakiosCommandBuffer:(HakiosMetalCommandBuffer *)commandBuffer
{
	self = [super initWithCommandBuffer:commandBuffer];
	if (self == nil) {
		return nil;
	}
	_commandBuffer = commandBuffer;
	return self;
}

- (void)dealloc
{
	[_pipeline release];
	for (unsigned i = 0; i < HM_MAX_BUFFERS; i++) {
		[_buffers[i] release];
	}
	for (unsigned i = 0; i < HM_MAX_TEXTURES; i++) {
		[_textures[i] release];
	}
	for (unsigned i = 0; i < HM_MAX_SAMPLERS; i++) {
		[_samplers[i] release];
	}
	[_scratch release];
	[super dealloc];
}

- (id)device { return [_commandBuffer device]; }
- (MTLDispatchType)dispatchType { return MTLDispatchTypeSerial; }

- (void)setComputePipelineState:(id)state
{
	HMT(HMT_PSO, _commandBuffer);   /* (redfin hm-trace) */
	if (state != nil && ![state isKindOfClass:[HakiosMetalComputePipelineState class]]) {
		hm_print("refused: a pipeline state of class %s is not this device's\n", class_getName(object_getClass(state)));
		snprintf(_refused, sizeof(_refused), "the pipeline state is not this device's");
		return;
	}
	[state retain];
	[_pipeline release];
	_pipeline = state;
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		hakios_metal_cb *fcb = [_commandBuffer hakiosCommandBuffer];
		const uint64_t pid = (uint64_t)(uintptr_t)_pipeline;
		hakios_metal_kernel *fk = _pipeline != nil ? [_pipeline hakiosKernel] : NULL;
		hakios_metal_framecap_cb_pipeline(fcb, pid, 1u, NULL, NULL, fk, 0u);
		hakios_metal_framecap_cb_event(fcb, 21, 3, pid, 0, 0, NULL, NULL, NULL, NULL, 0);
	}
}

- (void)setBuffer:(id)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (index >= HM_MAX_BUFFERS) {
		hm_print("refused: buffer index %lu is past Metal's table of %d\n", (unsigned long)index, HM_MAX_BUFFERS);
		snprintf(_refused, sizeof(_refused), "a buffer index past %d", HM_MAX_BUFFERS);
		return;
	}
	if (buffer != nil && ![buffer isKindOfClass:[HakiosMetalBuffer class]]) {
		hm_print("refused: the buffer at index %lu is a %s, not a buffer of this device\n", (unsigned long)index,
			 class_getName(object_getClass(buffer)));
		snprintf(_refused, sizeof(_refused), "the buffer at index %lu is not this device's", (unsigned long)index);
		return;
	}
	if (_buffers[index] == buffer && _offsets[index] == offset) {
		return;
	}
	[buffer retain];
	[_buffers[index] release];
	_buffers[index] = buffer;
	_offsets[index] = offset;
	if (buffer != nil && index + 1 > _highest) {
		_highest = (unsigned)index + 1;
	}
}

/* Metal's rule: this moves a buffer already bound at the index, so with nothing bound there is nothing to move */
- (void)setBufferOffset:(NSUInteger)offset atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (index < HM_MAX_BUFFERS && _buffers[index] != nil) {
		_offsets[index] = offset;
	}
}

- (void)setBuffers:(const id *)buffers offsets:(const NSUInteger *)offsets withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setBuffer:buffers[i] offset:offsets[i] atIndex:range.location + i];
	}
}

/* Metal's shorthand for small constant data: a buffer here, because that is what the kernel's binding is. The scratch
 * buffer is the encoder's until -endEncoding; hakios-metal keeps it alive past that until the GPU is done with it. */
- (void)setBytes:(const void *)bytes length:(NSUInteger)length atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	NSUInteger arenaOff = 0;
	HakiosMetalBuffer *arena = [_commandBuffer hakiosArenaBytes:bytes length:length offset:&arenaOff];
	if (arena != nil) {
		[self setBuffer:arena offset:arenaOff atIndex:index];
		return;
	}
	HakiosMetalBuffer *buffer = [[self device] newBufferWithBytes:bytes length:length options:0];

	if (buffer == nil) {
		snprintf(_refused, sizeof(_refused), "no scratch buffer for %lu bytes at index %lu", (unsigned long)length, (unsigned long)index);
		return;
	}
	if (_scratch == nil) {
		_scratch = [[NSMutableArray alloc] init];
	}
	[_scratch addObject:buffer];
	[self setBuffer:buffer offset:0 atIndex:index];
	[buffer release];
}

/*
 * Textures and samplers, stored BY INDEX and nothing more: Metal allows -setTexture: before -setComputePipelineState:, so
 * the kernel cannot be consulted here, and it is the dispatch (hakios_metal_cb_dispatch2, from the kernel's own declaration
 * of each index as a sampled texture or a written image) that routes a Metal texture index to a TEX_CONST slot or an IBO
 * slot, matches the texture's format against the kernel's element class and refuses by name what does not fit. The class
 * check is the one -setBuffer: makes: an object of another device, or one standing in for a texture, fails the dispatch.
 * Bound objects are retained until the encoder goes, as the buffers are; the dispatch keeps its own references past that.
 */
- (void)setTexture:(id)texture atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (index >= HM_MAX_TEXTURES) {
		hm_print("refused: texture index %lu is past Metal's table of %d\n", (unsigned long)index, HM_MAX_TEXTURES);
		snprintf(_refused, sizeof(_refused), "a texture index past %d", HM_MAX_TEXTURES);
		return;
	}
	if (texture != nil && ![texture isKindOfClass:[HakiosMetalTexture class]]) {
		hm_print("refused: the texture at index %lu is a %s, not a texture of this device\n", (unsigned long)index,
			 class_getName(object_getClass(texture)));
		snprintf(_refused, sizeof(_refused), "the texture at index %lu is not this device's", (unsigned long)index);
		return;
	}
	[texture retain];
	[_textures[index] release];
	_textures[index] = texture;
	if (texture != nil) {   /* (DSP-14) */
		const uint32_t sid = [(HakiosMetalTexture *)texture hakiosSurfaceID];
		if (sid != 0) [_commandBuffer hakiosFlushTurnedSurface:sid];
	}
	/* a surface read through a copy: the copy as the surface is now, and what a kernel writes back into the surface
	 * once the command buffer is done */
	[(HakiosMetalTexture *)texture hakiosRefreshShadow];
	[(HakiosMetalTexture *)texture hakiosShadowUse:_commandBuffer writer:NO];   /* (redfin hmv12) HM_SHADOW_WAIT */
	if (texture != nil && ([(HakiosMetalTexture *)texture usage] & MTLTextureUsageShaderWrite) != 0) {   /* (ws-hm-planes) */
		[(HakiosMetalTexture *)texture hmPlaneWritten:_commandBuffer];
	}
	if ([(HakiosMetalTexture *)texture hakiosIsShadow] && ([(HakiosMetalTexture *)texture usage] & MTLTextureUsageShaderWrite) != 0) {
		[(HakiosMetalTexture *)texture hakiosShadowUse:_commandBuffer writer:YES];
		if (hm_wb_sync()) {   /* (ws-hm-alib) HM_WB_SYNC */
			[(HakiosMetalCommandBuffer *)_commandBuffer hakiosAddWriteBack:texture blit:NO];
		} else {
		HakiosMetalTexture *written = [(HakiosMetalTexture *)texture retain];
		[_commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> cb) {
			(void)cb;
			[written hakiosWriteBackShadowFrom:cb];   /* (redfin hmv12) */
			[written release];
		}];
		}
	}
	if (texture != nil && index + 1 > _highestTexture) {
		_highestTexture = (unsigned)index + 1;
	}
}

- (void)setTextures:(const id *)textures withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setTexture:textures[i] atIndex:range.location + i];
	}
}

- (void)setSamplerState:(id)sampler atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (index >= HM_MAX_SAMPLERS) {
		hm_print("refused: sampler index %lu is past Metal's table of %d\n", (unsigned long)index, HM_MAX_SAMPLERS);
		snprintf(_refused, sizeof(_refused), "a sampler index past %d", HM_MAX_SAMPLERS);
		return;
	}
	if (sampler != nil && ![sampler isKindOfClass:[HakiosMetalSamplerState class]]) {
		hm_print("refused: the sampler at index %lu is a %s, not a sampler state of this device\n", (unsigned long)index,
			 class_getName(object_getClass(sampler)));
		snprintf(_refused, sizeof(_refused), "the sampler at index %lu is not this device's", (unsigned long)index);
		return;
	}
	[sampler retain];
	[_samplers[index] release];
	_samplers[index] = sampler;
	if (sampler != nil && index + 1 > _highestSampler) {
		_highestSampler = (unsigned)index + 1;
	}
}

- (void)setSamplerStates:(const id *)samplers withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setSamplerState:samplers[i] atIndex:range.location + i];
	}
}

/* (GPU-44) the binding's own LOD clamps (-hakiosClampedTo:max:); a foreign sampler goes on to its refusal as it is */
static id
hm_clamped_sampler(id sampler, float lodMinClamp, float lodMaxClamp)
{
	return [sampler isKindOfClass:[HakiosMetalSamplerState class]]
		? [(HakiosMetalSamplerState *)sampler hakiosClampedTo:lodMinClamp max:lodMaxClamp] : sampler;
}

- (void)setSamplerState:(id)sampler lodMinClamp:(float)lodMinClamp lodMaxClamp:(float)lodMaxClamp atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	[self setSamplerState:hm_clamped_sampler(sampler, lodMinClamp, lodMaxClamp) atIndex:index];
}

- (void)setSamplerStates:(const id *)samplers lodMinClamps:(const float *)lodMinClamps lodMaxClamps:(const float *)lodMaxClamps withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setSamplerState:samplers[i] lodMinClamp:lodMinClamps[i] lodMaxClamp:lodMaxClamps[i] atIndex:range.location + i];
	}
}

/*
 * Threadgroup memory a kernel declares without a size, for the encoder to supply ([[threadgroup(n)]] with no bound).
 * Index 0 is the argument the front end places past the kernel's static arrays, and each dispatch that follows is
 * given that much past them (hakios_metal_cb_set_threadgroup_length). A second index would start where the first one's
 * length ends, a layout the front end does not make, so a real length there fails the encoder's dispatches rather than
 * have the kernel read memory nobody gave it. (The compositor sends this for its display-dimming kernel.)
 */
/* (GPU-44) the region of the grid a kernel's [[stage_in]] is read for: the kernel fetches by its thread's position (air_to_nir.c), so
 * a region from 0, which covers the grid that is dispatched, is what happens anyway */
- (void)setStageInRegion:(MTLRegion)region
{
	if (region.origin.x != 0 || region.origin.y != 0 || region.origin.z != 0) {
		HM_ONCE("a stage-in region at (%lu, %lu, %lu): the attributes are read from the grid's own start\n", (unsigned long)region.origin.x,
			(unsigned long)region.origin.y, (unsigned long)region.origin.z);
	}
}

- (void)setStageInRegionWithIndirectBuffer:(id<MTLBuffer>)buffer indirectBufferOffset:(NSUInteger)offset
{
	(void)buffer;
	(void)offset;
	HM_ONCE("a stage-in region out of a buffer: the attributes are read for the grid that is dispatched\n");
}

- (void)setThreadgroupMemoryLength:(NSUInteger)length atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (index == 0) {
		_threadgroupLength = length;
		return;
	}
	if (length != 0) {
		hm_print("refused: %lu bytes of threadgroup memory at index %lu: one threadgroup argument (index 0) is served; "
			 "this encoder's dispatches are failed\n", (unsigned long)length, (unsigned long)index);
		snprintf(_refused, sizeof(_refused), "%lu bytes of dynamic threadgroup memory at index %lu cannot be given",
			 (unsigned long)length, (unsigned long)index);
	}
}

- (void)dispatchThreadgroups:(MTLSize)groups threadsPerThreadgroup:(MTLSize)threads
{
	HMT(HMT_COMPUTE, _commandBuffer);   /* (redfin hm-trace) */
	[self hakiosDispatch:groups indirect:nil offset:0 threads:threads];
}

/* both dispatches: GROUPS, or (ARGS not nil) the counts three words at OFFSET of ARGS, read by the GPU as it runs */
- (void)hakiosDispatch:(MTLSize)groups indirect:(id)args offset:(NSUInteger)offset threads:(MTLSize)threads
{
	HMT(HMT_COMPUTE, _commandBuffer);   /* (redfin hm-trace) */
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];
	hakios_metal_buffer *buffers[HM_MAX_BUFFERS];
	uint64_t offsets[HM_MAX_BUFFERS];
	hakios_metal_texture *textures[HM_MAX_TEXTURES];
	hakios_metal_sampler *samplers[HM_MAX_SAMPLERS];
	const unsigned g[3] = { (unsigned)groups.width, (unsigned)groups.height, (unsigned)groups.depth };
	const unsigned t[3] = { (unsigned)threads.width, (unsigned)threads.height, (unsigned)threads.depth };

	if (_pipeline == nil) {
		hm_print("refused: a dispatch with no pipeline state; the command buffer is failed\n");
		hakios_metal_cb_refuse(cb, "a dispatch with no pipeline state");
		return;
	}
	if (_refused[0] != '\0') {
		hm_print("refused: this dispatch, because %s; the command buffer is failed\n", _refused);
		hakios_metal_cb_refuse(cb, _refused);
		return;
	}
	for (unsigned i = 0; i < _highest; i++) {
		if (_buffers[i] != nil && [_buffers[i] hakiosHasCallerBytes]) {
			[_buffers[i] hakiosBeginUseOn:_commandBuffer];
		}
		buffers[i] = _buffers[i] != nil ? [_buffers[i] hakiosBuffer] : NULL;
		offsets[i] = _offsets[i];
	}
	for (unsigned i = 0; i < _highestTexture; i++) {
		textures[i] = _textures[i] != nil ? (([_textures[i] usage] & MTLTextureUsageShaderWrite) != 0 ? [_textures[i] hakiosTexture] : [_textures[i] hakiosSampledTexture]) : NULL;
	}
	for (unsigned i = 0; i < _highestSampler; i++) {
		samplers[i] = _samplers[i] != nil ? [_samplers[i] hakiosSampler] : NULL;
	}
	/* hakios-metal judges the bindings against the kernel's own declaration (a missing buffer, texture or sampler, an
	 * offset that is not a multiple of 4, a size the metadata contradicts, a texture whose format is not the kernel's
	 * element class or that was made without write usage where the kernel writes) and refuses by name; the command
	 * buffer then ends in error with that sentence, and it is printed here as well. The arrays go up to their
	 * watermarks: an entry past what the kernel declares is ignored there, as Metal ignores it. */
	hakios_metal_cb_set_threadgroup_length(cb, (unsigned)_threadgroupLength);
	if (args != nil && ![args respondsToSelector:@selector(hakiosBuffer)]) {
		hm_print("refused: an indirect dispatch whose argument buffer is not this device's; the command buffer is failed\n");
		hakios_metal_cb_refuse(cb, "an indirect dispatch's argument buffer from another device");
		return;
	}
	if (args != nil ? hakios_metal_cb_dispatch_indirect(cb, [_pipeline hakiosKernel], [(HakiosMetalBuffer *)args hakiosBuffer], (uint64_t)offset, t,
							    buffers, offsets, _highest, textures, _highestTexture, samplers, _highestSampler) != 0
			: hakios_metal_cb_dispatch2(cb, [_pipeline hakiosKernel], g, t, buffers, offsets, _highest, textures, _highestTexture,
						    samplers, _highestSampler) != 0) {
		hm_print("refused: a dispatch of %s over %ux%ux%u groups of %ux%ux%u with %u buffer, %u texture and %u sampler slots: %s\n",
			 hakios_metal_kernel_name([_pipeline hakiosKernel]), g[0], g[1], g[2], t[0], t[1], t[2], _highest, _highestTexture,
			 _highestSampler, hakios_metal_error());
		hakios_metal_cb_refuse(cb, hakios_metal_error());
	}
}

/* Metal counts threads here and threadgroups above; a grid that does not divide evenly is refused rather than rounded,
 * because rounding would run threads the application did not ask for (hakios-metal has no partial-group support) */
- (void)hakiosDispatchThreads:(MTLSize)grid threadsPerThreadgroup:(MTLSize)threads
{
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];
	hakios_metal_buffer *buffers[HM_MAX_BUFFERS];
	uint64_t offsets[HM_MAX_BUFFERS];
	hakios_metal_texture *textures[HM_MAX_TEXTURES];
	hakios_metal_sampler *samplers[HM_MAX_SAMPLERS];
	const unsigned g[3] = { (unsigned)grid.width, (unsigned)grid.height, (unsigned)grid.depth };
	const unsigned t[3] = { (unsigned)threads.width, (unsigned)threads.height, (unsigned)threads.depth };

	if (_pipeline == nil) {
		hm_print("refused: a dispatch with no pipeline state; the command buffer is failed\n");
		hakios_metal_cb_refuse(cb, "a dispatch with no pipeline state");
		return;
	}
	if (_refused[0] != '\0') {
		hm_print("refused: this dispatch, because %s; the command buffer is failed\n", _refused);
		hakios_metal_cb_refuse(cb, _refused);
		return;
	}
	for (unsigned i = 0; i < _highest; i++) {
		if (_buffers[i] != nil && [_buffers[i] hakiosHasCallerBytes]) {
			[_buffers[i] hakiosBeginUseOn:_commandBuffer];
		}
		buffers[i] = _buffers[i] != nil ? [_buffers[i] hakiosBuffer] : NULL;
		offsets[i] = _offsets[i];
	}
	for (unsigned i = 0; i < _highestTexture; i++) {
		textures[i] = _textures[i] != nil ? (([_textures[i] usage] & MTLTextureUsageShaderWrite) != 0 ? [_textures[i] hakiosTexture] : [_textures[i] hakiosSampledTexture]) : NULL;
	}
	for (unsigned i = 0; i < _highestSampler; i++) {
		samplers[i] = _samplers[i] != nil ? [_samplers[i] hakiosSampler] : NULL;
	}
	hakios_metal_cb_set_threadgroup_length(cb, (unsigned)_threadgroupLength);
	if (hakios_metal_cb_dispatch_threads(cb, [_pipeline hakiosKernel], g, t, buffers, offsets, _highest,
	    textures, _highestTexture, samplers, _highestSampler) != 0) {
		hm_print("refused: a non-uniform dispatch of %s over %ux%ux%u threads (group %ux%ux%u): %s\n",
			 hakios_metal_kernel_name([_pipeline hakiosKernel]), g[0], g[1], g[2], t[0], t[1], t[2], hakios_metal_error());
		hakios_metal_cb_refuse(cb, hakios_metal_error());
	}
}

- (void)dispatchThreads:(MTLSize)threads threadsPerThreadgroup:(MTLSize)size
{
	HMT(HMT_COMPUTE, _commandBuffer);   /* (redfin hm-trace) */
	MTLSize groups;

	if (size.width == 0 || size.height == 0 || size.depth == 0) {
		hm_print("refused: zero threadgroup size %lux%lux%lu in dispatchThreads\n",
			 (unsigned long)size.width, (unsigned long)size.height, (unsigned long)size.depth);
		hakios_metal_cb_refuse([_commandBuffer hakiosCommandBuffer], "zero threadgroup size in dispatchThreads");
		return;
	}
	if (threads.width == 0 || threads.height == 0 || threads.depth == 0) return;
	if (threads.width % size.width == 0 && threads.height % size.height == 0 && threads.depth % size.depth == 0) {
		groups = MTLSizeMake(threads.width / size.width, threads.height / size.height, threads.depth / size.depth);
		[self dispatchThreadgroups:groups threadsPerThreadgroup:size];
		return;
	}
	if (!hm_nonuniform_tg_on()) {
		hm_print("refused: %lux%lux%lu threads do not divide into groups of %lux%lux%lu; the command buffer is failed\n",
			 (unsigned long)threads.width, (unsigned long)threads.height, (unsigned long)threads.depth,
			 (unsigned long)size.width, (unsigned long)size.height, (unsigned long)size.depth);
		hakios_metal_cb_refuse([_commandBuffer hakiosCommandBuffer], "a thread grid that does not divide into its threadgroups");
		return;
	}
	[self hakiosDispatchThreads:threads threadsPerThreadgroup:size];
}

/* An indirect dispatch reads its grid out of GPU memory as it runs (CP_EXEC_CS_INDIRECT): an earlier dispatch may
 * write it, so nothing here reads it; the core copies it where the kernel's own grid constants load from */
- (void)dispatchThreadgroupsWithIndirectBuffer:(id)buffer indirectBufferOffset:(NSUInteger)offset threadsPerThreadgroup:(MTLSize)size
{
	HMT(HMT_COMPUTE, _commandBuffer);   /* (redfin hm-trace) */
	[self hakiosDispatch:MTLSizeMake(0, 0, 0) indirect:buffer offset:offset threads:size];
}

/*
 * Served by construction, every one of these: hakios-metal invalidates the GPU's caches before each dispatch and
 * flushes them after it, one queue runs its command buffers in commit order, and every allocation is resident for its
 * whole life. A barrier, a fence or a residency request asks for an ordering that is already the only one there is.
 */
- (void)memoryBarrierWithScope:(MTLBarrierScope)scope { (void)scope; }
- (void)memoryBarrierWithResources:(const id *)resources count:(NSUInteger)count { (void)resources; (void)count; }
- (void)updateFence:(id)fence  { (void)fence; }
- (void)waitForFence:(id)fence { (void)fence; }
- (void)useResource:(id)resource usage:(MTLResourceUsage)usage { (void)resource; (void)usage; }
- (void)useResources:(const id *)resources count:(NSUInteger)count usage:(MTLResourceUsage)usage { (void)resources; (void)count; (void)usage; }
- (void)useHeap:(id)heap { (void)heap; }
- (void)useHeaps:(const id *)heaps count:(NSUInteger)count { (void)heaps; (void)count; }

/* abstract in _MTLCommandEncoder (inheriting it aborts); a packing hint the compiler decides for itself here */
- (void)setThreadgroupPackingDisabled:(BOOL)disabled { (void)disabled; }

/* The three the AGX compute context answers and <MTLComputeCommandEncoderSPI> declares (a protocol not in this
 * process): substreams are an Apple GPU's several independent streams, ordered by progress counters. There is one
 * stream here, replayed in record order, so selecting another cannot move work, a signal has nobody to reach and a
 * wait is already satisfied -- stricter ordering than asked for, which is the safe direction. A non-zero substream is
 * the case where that argument stops being true, hence the line. */
- (void)setSubstream:(unsigned)substream
{
	if (substream != 0) {
		HM_ONCE("a dispatch was directed to substream %u; one stream here, so it runs in record order instead\n", substream);
	}
}
- (void)signalProgress:(unsigned)value { (void)value; }
- (void)waitForProgress:(unsigned)value { (void)value; }

/* function tables, acceleration structures, stage-in regions, imageblocks and indirect command buffers are declared by
 * <MTLComputeCommandEncoder> and refused through -forwardInvocation: above, by name */

- (void)endEncoding
{
	HMT(HMT_PASS, _commandBuffer);   /* (redfin hm-trace) */
	/* the bindings were handed to hakios-metal at each dispatch, which holds them until the GPU is done */
	[_scratch release];
	_scratch = nil;
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		hakios_metal_framecap_cb_event([_commandBuffer hakiosCommandBuffer], 13, 3, 0, 0, 0, NULL, NULL, NULL, NULL, 0);
	}
	hm_perf_end([_commandBuffer hakiosCommandBuffer], self);   /* (ws-hm-perf) HM_PERF */
	[super endEncoding];   /* MUST: the base class retains the command buffer and this is what releases it */
}

@end

/* ============================================================================================================
 * The render encoder: one colour attachment, state by value, each draw one pass of hakios-metal's
 * ============================================================================================================ */

@implementation HakiosMetalRenderCommandEncoder

/* The public protocol is defined only in the AGX bundle on this phone (as MTLComputeCommandEncoder is); the @protocol()
 * reference compiles it into this image, and the catch-all finds every member's encoding through it. */
+ (void)load
{
	hm_adopt(self, @protocol(MTLRenderCommandEncoder), "MTLRenderCommandEncoder");
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)sel
{
	NSMethodSignature *s = [super methodSignatureForSelector:sel];

	return s != nil ? s : hm_signature([self class], sel);
}

/* A refused binding or state (tile buffers, function tables, imageblocks ...) is remembered and the next draw is FAILED
 * by it, as the compute encoder does: a pass drawn without one of its inputs draws something, and that something would
 * look like a result. */
- (void)forwardInvocation:(NSInvocation *)invocation
{
	hm_forward(self, invocation);
	if (_refused[0] == '\0') {
		snprintf(_refused, sizeof(_refused), "-%s was refused on this encoder", sel_getName([invocation selector]));
	}
}

/* Reached for the 34 methods _MTLCommandEncoder declares ABSTRACT (their bodies are doesNotRecognizeSelector:): the
 * object and mesh stage setters, invalidateCompressedTexture: and setThreadgroupPackingDisabled: (overridden below).
 * They are members of <MTLRenderCommandEncoder>, so the usual sentence would be false; this one says what they are. */
- (void)doesNotRecognizeSelector:(SEL)sel
{
	hm_refusal(self, sel, hm_protocol_signature([self class], sel) != nil
			       ? "is abstract in Metal's _MTLCommandEncoder (an object/mesh stage or compressed-texture method); "
				 "mesh shading is not served here, and it raises as Metal's own body does"
			       : "is declared by no protocol in this process and implemented by nothing in its class chain; it raises");
	[super doesNotRecognizeSelector:sel];
}

- (instancetype)initWithHakiosCommandBuffer:(HakiosMetalCommandBuffer *)commandBuffer pass:(const struct hakios_metal_render_pass *)pass
			       colorTexture:(HakiosMetalTexture *)texture
{
	return [self initWithHakiosCommandBuffer:commandBuffer pass:pass colorTexture:texture sub:NULL];
}

/* where this encoder's work is recorded: the command buffer's, or a sub-encoder's own */
- (hakios_metal_cb *)hakiosCb
{
	return _sub != NULL ? _sub : [_commandBuffer hakiosCommandBuffer];
}

- (instancetype)initWithHakiosCommandBuffer:(HakiosMetalCommandBuffer *)commandBuffer pass:(const struct hakios_metal_render_pass *)pass
			       colorTexture:(HakiosMetalTexture *)texture sub:(hakios_metal_cb *)sub
{
	self = [super initWithCommandBuffer:commandBuffer];   /* retains the buffer; -endEncoding gives it back */
	if (self == nil) {
		return nil;
	}
	_commandBuffer = commandBuffer;
	_sub = sub;
	_colorTexture = [texture retain];
	_pass = *pass;
	_frontFacingWinding = MTLWindingClockwise;   /* Metal's default */
	_hmFast = hm_plug_fast();   /* (ws-hm-plugcpu) */
	if (_hmFast) {
		_hmHooks = (hm_tracing() || hm_skip_word() != NULL ? 2 : 0) | (hm_dump_cfg_on() ? 4 : 0) |
			   (hm_timeline_on() ? 8 : 0);
	}
	_hmOffscreenRT = (texture != nil && ([texture iosurface] == NULL ||
					     (unsigned long long)[texture width] * [texture height] < 2000000ULL ||
					     !hm_frame_target(texture)));
	return self;
}

/* (GPU-44) the slice a resolve writes: a 3D texture's plane, an array's layer or a cube's face */
static unsigned
hm_resolve_slice(MTLRenderPassAttachmentDescriptor *a)
{
	return (unsigned)([[a resolveTexture] textureType] == MTLTextureType3D ? [a resolveDepthPlane] : [a resolveSlice]);
}

/* whether a depth or stencil attachment has samples of its own and a texture of this device to resolve them into */
static BOOL
hm_depth_resolves(MTLRenderPassAttachmentDescriptor *a)
{
	id from = [a texture], to = [a resolveTexture];

	return [from isKindOfClass:[HakiosMetalTexture class]] && [to isKindOfClass:[HakiosMetalTexture class]] &&
	       hakios_metal_texture_samples([(HakiosMetalTexture *)from hakiosTexture]) > 1 && hakios_metal_texture_samples([(HakiosMetalTexture *)to hakiosTexture]) == 1;
}

/* one resolve, after the pass: FROM's samples into TO, pixel for pixel; one the core refuses fails the command buffer */
static void
hm_resolve(hakios_metal_cb *cb, HakiosMetalTexture *from, HakiosMetalTexture *to, unsigned level, unsigned slice, const char *what, unsigned index)
{
	const unsigned w = (unsigned)[from width], h = (unsigned)[from height];

	if (hakios_metal_cb_blit_slice(cb, [from hakiosTexture], 0, 0, 0, 0, w, h, [to hakiosTexture], level, slice, 0, 0, w, h, 0) != 0) {
		hm_print("refused: the resolve of %s attachment %u: %s\n", what, index, hakios_metal_error());
		hakios_metal_cb_refuse(cb, hakios_metal_error());
	}
}

/* (GPU-44) the stencil's, sample 0: Metal's default stencil resolve filter, and the depth resolve's sample as well */
static void
hm_resolve_stencil(hakios_metal_cb *cb, HakiosMetalTexture *from, HakiosMetalTexture *to)
{
	if (hakios_metal_cb_resolve_stencil(cb, [from hakiosTexture], [to hakiosTexture]) != 0) {
		hm_print("refused: the resolve of the stencil attachment: %s\n", hakios_metal_error());
		hakios_metal_cb_refuse(cb, hakios_metal_error());
	}
}

/* (GPU-46) HM_UBWC_STANDIN: the picture is drawn compressed and copied into TARGET after the pass */
- (void)hakiosDrawInto:(HakiosMetalTexture *)standin insteadOf:(HakiosMetalTexture *)target key:(uint64_t)key
{
	_hmStandinKey = key;
	if (standin == nil) {
		return;
	}
	_hmStandin = YES;
	_pass.color0 = [standin hakiosTexture];
	_resolveFrom[0] = [standin retain];
	_resolveTo[0] = [target retain];
	_resolving[0] = _pass.store_action != MTLStoreActionDontCare;
	_pass.store_action = MTLStoreActionStore;
}

- (void)hakiosTakeResolves:(MTLRenderPassDescriptor *)descriptor
{
	for (NSUInteger i = 0; i < 8; i++) {
		MTLRenderPassColorAttachmentDescriptor *c = [[descriptor colorAttachments] objectAtIndexedSubscript:i];
		MTLStoreAction a = [c storeAction];

		if (c == nil || [c texture] == nil || [c resolveTexture] == nil) {
			continue;
		}
		_resolveFrom[i] = [(HakiosMetalTexture *)[c texture] retain];
		_resolveTo[i] = [(HakiosMetalTexture *)[c resolveTexture] retain];
		_resolveLevel[i] = (unsigned)[c resolveLevel];
		_resolveSlice[i] = hm_resolve_slice(c);
		_resolving[i] = a == MTLStoreActionMultisampleResolve || a == MTLStoreActionStoreAndMultisampleResolve || a == MTLStoreActionUnknown;
	}
	/* (GPU-44) the depth attachment's, sample 0 (the default depth resolve filter; the others are said once) */
	MTLRenderPassDepthAttachmentDescriptor *da = [descriptor depthAttachment];

	if (hm_depth_resolves(da)) {
		const MTLStoreAction a = [da storeAction];

		_depthResolveFrom = [(HakiosMetalTexture *)[da texture] retain];
		_depthResolveTo = [(HakiosMetalTexture *)[da resolveTexture] retain];
		_depthResolveLevel = (unsigned)[da resolveLevel];
		_depthResolveSlice = hm_resolve_slice(da);
		_depthResolving = a == MTLStoreActionMultisampleResolve || a == MTLStoreActionStoreAndMultisampleResolve || a == MTLStoreActionUnknown;
		if ([da depthResolveFilter] != MTLMultisampleDepthResolveFilterSample0) {
			HM_ONCE("depth resolve filter %lu (min or max): sample 0 is what is resolved\n", (unsigned long)[da depthResolveFilter]);
		}
	}
	MTLRenderPassStencilAttachmentDescriptor *sa = [descriptor stencilAttachment];

	if (hm_depth_resolves(sa)) {
		const MTLStoreAction a = [sa storeAction];

		_stencilResolveFrom = [(HakiosMetalTexture *)[sa texture] retain];
		_stencilResolveTo = [(HakiosMetalTexture *)[sa resolveTexture] retain];
		_stencilResolving = a == MTLStoreActionMultisampleResolve || a == MTLStoreActionStoreAndMultisampleResolve || a == MTLStoreActionUnknown;
	}
}

- (void)dealloc
{
	for (unsigned i = 0; i < 8; i++) {
		[_resolveFrom[i] release];
		[_resolveTo[i] release];
	}
	[_depthResolveFrom release];
	[_depthResolveTo release];
	[_stencilResolveFrom release];
	[_stencilResolveTo release];
	[_colorTexture release];
	[_pipeline release];
	for (unsigned i = 0; i < HM_MAX_BUFFERS; i++) {
		[_vsBuffers[i] release];
		[_fsBuffers[i] release];
	}
	for (unsigned i = 0; i < HM_MAX_TEXTURES; i++) {
		[_fsTextures[i] release];
		[_vsTextures[i] release];
	}
	for (unsigned i = 0; i < HM_MAX_SAMPLERS; i++) {
		[_fsSamplers[i] release];
		[_vsSamplers[i] release];
	}
	[_scratch release];
	[_visibilityCounted release];
	[super dealloc];
}

- (id)device { return [_commandBuffer device]; }

/* --- the pipeline --- */

- (void)setRenderPipelineState:(id)state
{
	HMT(HMT_PSO, _commandBuffer);   /* (redfin hm-trace) */
	if (state != nil && ![state isKindOfClass:[HakiosMetalRenderPipelineState class]]) {
		static int told;
		char what[160];
		snprintf(what, sizeof(what), "refused: a render pipeline state %p of class %s is not this device's:", (void *)state,
			 class_getName(object_getClass(state)));
		if (told++ < 4) hm_print_callers(what);
		else hm_print("%s\n", what);
		snprintf(_refused, sizeof(_refused), "the render pipeline state is not this device's");
		return;
	}
	[state retain];
	[_pipeline release];
	_pipeline = state;
	if (_hmFast) {   /* (ws-hm-plugcpu) the name is the program's for its life */
		const char *name = _pipeline != nil ? hakios_metal_program_name([_pipeline hakiosProgram]) : NULL;

		_hmPipeLuma = name != NULL && strstr(name, "+luma_boost_l") != NULL;
	}
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		hakios_metal_cb *fcb = [self hakiosCb];
		const uint64_t pid = (uint64_t)(uintptr_t)_pipeline;
		hakios_metal_program *fp = _pipeline != nil ? [_pipeline hakiosProgram] : NULL;
		const char *pname = fp != NULL ? hakios_metal_program_name(fp) : NULL;
		hakios_metal_framecap_cb_pipeline(fcb, pid, 0u, pname, fp, NULL, 0u);
		hakios_metal_framecap_cb_event(fcb, 20, 0, pid, 0, 0, NULL, pname, NULL, NULL, 0);
	}
}

/* --- viewport and scissor: stored, handed to the draw; unset means the whole attachment (znear 0, zfar 1) --- */

- (void)setViewport:(MTLViewport)viewport
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_viewport.x = viewport.originX;
	_viewport.y = viewport.originY;
	_viewport.width = viewport.width;
	_viewport.height = viewport.height;
	_viewport.znear = viewport.znear;
	_viewport.zfar = viewport.zfar;
	_hasViewport = YES;
	_viewportCount = 0;
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		uint32_t a[6] = {(uint32_t)(int32_t)viewport.originX, (uint32_t)(int32_t)viewport.originY,
				 (uint32_t)(int32_t)viewport.width, (uint32_t)(int32_t)viewport.height,
				 (uint32_t)(viewport.znear * 1000.0), (uint32_t)(viewport.zfar * 1000.0)};
		hakios_metal_framecap_cb_event([self hakiosCb], 22, 0, 0, 0, 0, a, NULL, NULL, NULL, 0);
	}
}

- (void)setViewports:(const MTLViewport *)viewports count:(NSUInteger)count
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	if (count == 0 || count > 16 || viewports == NULL) {
		hm_print("refused: %lu viewports; 1 to 16 are served; the next draw is failed\n", (unsigned long)count);
		snprintf(_refused, sizeof(_refused), "%lu viewports were set; 1 to 16 are served", (unsigned long)count);
		return;
	}
	[self setViewport:viewports[0]];
	if (count == 1) return;
	for (NSUInteger i = 0; i < count; i++) {
		_viewports[i] = (struct hakios_metal_viewport){ viewports[i].originX, viewports[i].originY, viewports[i].width, viewports[i].height,
								viewports[i].znear, viewports[i].zfar };
	}
	_viewportCount = (unsigned)count;
}

- (void)setScissorRect:(MTLScissorRect)rect
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_scissor.x = (unsigned)rect.x;
	_scissor.y = (unsigned)rect.y;
	_scissor.width = (unsigned)rect.width;
	_scissor.height = (unsigned)rect.height;
	_hasScissor = YES;
	_scissorCount = 0;
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		uint32_t a[6] = {(uint32_t)rect.x, (uint32_t)rect.y, (uint32_t)rect.width, (uint32_t)rect.height, 0, 0};
		hakios_metal_framecap_cb_event([self hakiosCb], 23, 0, 0, 0, 0, a, NULL, NULL, NULL, 0);
	}
}

- (void)setScissorRects:(const MTLScissorRect *)rects count:(NSUInteger)count
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	if (count == 0 || count > 16 || rects == NULL) {
		hm_print("refused: %lu scissor rectangles; 1 to 16 are served; the next draw is failed\n", (unsigned long)count);
		snprintf(_refused, sizeof(_refused), "%lu scissor rectangles were set; 1 to 16 are served", (unsigned long)count);
		return;
	}
	[self setScissorRect:rects[0]];
	if (count == 1) return;
	for (NSUInteger i = 0; i < count; i++) {
		_scissors[i] = (struct hakios_metal_scissor){ (unsigned)rects[i].x, (unsigned)rects[i].y, (unsigned)rects[i].width, (unsigned)rects[i].height };
	}
	_scissorCount = (unsigned)count;
}

/* --- the buffer tables, one per stage, stored by index as the compute encoder stores its own --- */

/* a buffer of this device at INDEX of TABLE, or the reason it cannot be; nil unbinds */
- (void)hakiosBind:(id)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index stage:(const char *)stage
	     table:(HakiosMetalBuffer **)table offsets:(uint64_t *)offsets highest:(unsigned *)highest
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (index >= HM_MAX_BUFFERS) {
		hm_print("refused: %s buffer index %lu is past Metal's table of %d\n", stage, (unsigned long)index, HM_MAX_BUFFERS);
		snprintf(_refused, sizeof(_refused), "a %s buffer index past %d", stage, HM_MAX_BUFFERS);
		return;
	}
	if (buffer != nil && ![buffer isKindOfClass:[HakiosMetalBuffer class]]) {
		hm_print("refused: the %s buffer at index %lu is a %s, not a buffer of this device\n", stage, (unsigned long)index,
			 class_getName(object_getClass(buffer)));
		snprintf(_refused, sizeof(_refused), "the %s buffer at index %lu is not this device's", stage, (unsigned long)index);
		return;
	}
	if (table[index] == buffer && offsets[index] == offset) {
		return;
	}
	[buffer retain];
	[table[index] release];
	table[index] = buffer;
	offsets[index] = offset;
	if (_hmFast) {   /* (ws-hm-plugcpu) */
		(table == _vsBuffers ? _hmVsH : _hmFsH)[index] = buffer != nil ? [(HakiosMetalBuffer *)buffer hakiosBuffer] : NULL;
	}
	if (buffer != nil && index + 1 > *highest) {
		*highest = (unsigned)index + 1;
	}
}

- (void)setVertexBuffer:(id)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	[self hakiosBind:buffer offset:offset atIndex:index stage:"vertex" table:_vsBuffers offsets:_vsOffsets highest:&_vsHighest];
}

- (void)setFragmentBuffer:(id)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	[self hakiosBind:buffer offset:offset atIndex:index stage:"fragment" table:_fsBuffers offsets:_fsOffsets highest:&_fsHighest];
}

/* Metal's rule: this moves a buffer already bound at the index, so with nothing bound there is nothing to move */
- (void)setVertexBufferOffset:(NSUInteger)offset atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (index < HM_MAX_BUFFERS && _vsBuffers[index] != nil) {
		_vsOffsets[index] = offset;
	}
}

- (void)setFragmentBufferOffset:(NSUInteger)offset atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (index < HM_MAX_BUFFERS && _fsBuffers[index] != nil) {
		_fsOffsets[index] = offset;
	}
}

- (void)setVertexBuffers:(const id *)buffers offsets:(const NSUInteger *)offsets withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setVertexBuffer:buffers[i] offset:offsets[i] atIndex:range.location + i];
	}
}

- (void)setFragmentBuffers:(const id *)buffers offsets:(const NSUInteger *)offsets withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setFragmentBuffer:buffers[i] offset:offsets[i] atIndex:range.location + i];
	}
}

/* Metal's shorthand for small constant data: a buffer here, because that is what a stage's binding is. The scratch buffer
 * is the encoder's until -endEncoding; hakios-metal keeps it alive past that until the GPU is done with it. */
- (HakiosMetalBuffer *)hakiosScratch:(const void *)bytes length:(NSUInteger)length stage:(const char *)stage index:(NSUInteger)index
{
	HakiosMetalBuffer *buffer = [[self device] newBufferWithBytes:bytes length:length options:0];

	if (buffer != nil && bytes != NULL && hakios_metal_nouc() && [buffer hakiosBuffer] != NULL) {   /* (ws-hm-int12) HM_NOUC */
		(void)hakios_metal_buffer_set_shadow([buffer hakiosBuffer], bytes, length);
	}
	if (buffer == nil) {
		snprintf(_refused, sizeof(_refused), "no scratch buffer for %lu %s bytes at index %lu", (unsigned long)length, stage, (unsigned long)index);
		return nil;
	}
	if (_scratch == nil) {
		_scratch = [[NSMutableArray alloc] init];
	}
	[_scratch addObject:buffer];
	[buffer release];
	return buffer;
}

- (void)setVertexBytes:(const void *)bytes length:(NSUInteger)length atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		uint32_t a[6] = {(uint32_t)index, 0, 0, (uint32_t)length, 1u, 0};
		hakios_metal_framecap_cb_event([self hakiosCb], 27, 1, 0, 0, 0, a, "setVertexBytes", NULL, bytes, (unsigned)length);
	}
	NSUInteger arenaOff = 0;
	HakiosMetalBuffer *arena = [_commandBuffer hakiosArenaBytes:bytes length:length offset:&arenaOff];
	if (arena != nil) {
		[self setVertexBuffer:arena offset:arenaOff atIndex:index];
		return;
	}
	HakiosMetalBuffer *buffer = [self hakiosScratch:bytes length:length stage:"vertex" index:index];

	if (buffer != nil) {
		[self setVertexBuffer:buffer offset:0 atIndex:index];
	}
}

- (void)setFragmentBytes:(const void *)bytes length:(NSUInteger)length atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		uint32_t a[6] = {(uint32_t)index, 0, 0, (uint32_t)length, 1u, 0};
		hakios_metal_framecap_cb_event([self hakiosCb], 27, 2, 0, 0, 0, a, "setFragmentBytes", NULL, bytes, (unsigned)length);
	}
	NSUInteger arenaOff = 0;
	HakiosMetalBuffer *arena = [_commandBuffer hakiosArenaBytes:bytes length:length offset:&arenaOff];
	if (arena != nil) {
		[self setFragmentBuffer:arena offset:arenaOff atIndex:index];
		return;
	}
	HakiosMetalBuffer *buffer = [self hakiosScratch:bytes length:length stage:"fragment" index:index];

	if (buffer != nil) {
		[self setFragmentBuffer:buffer offset:0 atIndex:index];
	}
}

/* --- textures and samplers in a render stage: the fragment stage's go to the draw calls (SB6_FS_TEX, the prefetch), the
 * vertex stage's to hakios_metal_cb_set_vertex_textures before each draw (SB6_VS_TEX); one path for both --- */
- (void)hakiosSetTexture:(id)texture atIndex:(NSUInteger)index vertex:(BOOL)vertex
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	const char *stage = vertex ? "vertex" : "fragment";
	if (index >= HM_MAX_TEXTURES) {
		hm_print("refused: %s texture index %lu is past Metal's table of %d\n", stage, (unsigned long)index, HM_MAX_TEXTURES);
		snprintf(_refused, sizeof(_refused), "a %s texture index past %d", stage, HM_MAX_TEXTURES);
		return;
	}
	if (texture != nil && ![texture isKindOfClass:[HakiosMetalTexture class]]) {
		hm_print("refused: the %s texture at index %lu is a %s, not a texture of this device\n", stage, (unsigned long)index,
			 class_getName(object_getClass(texture)));
		snprintf(_refused, sizeof(_refused), "the %s texture at index %lu is not this device's", stage, (unsigned long)index);
		return;
	}
	HakiosMetalTexture **table = vertex ? _vsTextures : _fsTextures;
	if (table[index] == texture && (texture == nil || (((HakiosMetalTexture *)texture)->_hmPlainTex && _commandBuffer->_turned == nil))) {
		return;
	}
	unsigned *highest = vertex ? &_vsHighestTexture : &_fsHighestTexture;
	[texture retain];
	[table[index] release];
	table[index] = texture;
	if (texture != nil) {
		HakiosMetalTexture *ht = (HakiosMetalTexture *)texture;
		if (__builtin_expect(_commandBuffer->_turned != nil, 0) && [self hakiosCb] == [_commandBuffer hakiosCommandBuffer]) {   /* (DSP-14) */
			const uint32_t sid = [ht hakiosSurfaceID];
			if (sid != 0 && [ht hakiosTexture] != _pass.color0) {
				[_commandBuffer hakiosFlushTurnedSurface:sid];
			}
		}
		if (_hmFast) {   /* (ws-hm-plugcpu) */
			(vertex ? _hmVsTexH : _hmFsTexH)[index] = [ht hakiosSampledTexture];
		}
		if (__builtin_expect(!ht->_hmPlainTex, 0)) {
			[ht hakiosRefreshShadow];
			[ht hakiosShadowUse:_commandBuffer writer:NO];   /* (redfin hmv12) HM_SHADOW_WAIT */
		}
		if (index + 1 > *highest) *highest = (unsigned)index + 1;
		if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
			const unsigned origin = hakios_metal_texture_origin([ht hakiosTexture]);
			uint32_t tf = (origin == 3 ? (1u << 12) : 0u) | ([ht storageMode] == MTLStorageModeMemoryless ? (1u << 13) : 0u);
			uint32_t a[6] = {(uint32_t)index, (uint32_t)[ht width], (uint32_t)[ht height], (uint32_t)[ht pixelFormat],
					 (origin == 3 ? 1u : 0u) | ([ht storageMode] == MTLStorageModeMemoryless ? 2u : 0u),
					 (uint32_t)[ht sampleCount]};
			hakios_metal_framecap_cb_event([self hakiosCb], 28, vertex ? 1u : 2u, 0, tf, 0, a, NULL, NULL, NULL, 0);
		}
	} else if (_hmFast) {
		(vertex ? _hmVsTexH : _hmFsTexH)[index] = NULL;
	}
}
- (void)hakiosSetSampler:(id)sampler atIndex:(NSUInteger)index vertex:(BOOL)vertex
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	const char *stage = vertex ? "vertex" : "fragment";
	if (index >= HM_MAX_SAMPLERS) {
		hm_print("refused: %s sampler index %lu is past Metal's table of %d\n", stage, (unsigned long)index, HM_MAX_SAMPLERS);
		snprintf(_refused, sizeof(_refused), "a %s sampler index past %d", stage, HM_MAX_SAMPLERS);
		return;
	}
	if (sampler != nil && ![sampler isKindOfClass:[HakiosMetalSamplerState class]]) {
		hm_print("refused: the %s sampler at index %lu is a %s, not a sampler state of this device\n", stage, (unsigned long)index,
			 class_getName(object_getClass(sampler)));
		snprintf(_refused, sizeof(_refused), "the %s sampler at index %lu is not this device's", stage, (unsigned long)index);
		return;
	}
	HakiosMetalSamplerState **table = vertex ? _vsSamplers : _fsSamplers;
	if (table[index] == sampler) {
		return;
	}
	unsigned *highest = vertex ? &_vsHighestSampler : &_fsHighestSampler;
	[sampler retain];
	[table[index] release];
	table[index] = sampler;
	if (_hmFast) {   /* (ws-hm-plugcpu) */
		(vertex ? _hmVsSampH : _hmFsSampH)[index] = sampler != nil ? [(HakiosMetalSamplerState *)sampler hakiosSampler] : NULL;
	}
	if (sampler != nil && index + 1 > *highest) {
		*highest = (unsigned)index + 1;
	}
}
- (void)setVertexTexture:(id)texture atIndex:(NSUInteger)index           { [self hakiosSetTexture:texture atIndex:index vertex:YES]; }
- (void)setFragmentTexture:(id)texture atIndex:(NSUInteger)index         { [self hakiosSetTexture:texture atIndex:index vertex:NO]; }
- (void)setVertexSamplerState:(id)sampler atIndex:(NSUInteger)index      { [self hakiosSetSampler:sampler atIndex:index vertex:YES]; }
- (void)setFragmentSamplerState:(id)sampler atIndex:(NSUInteger)index    { [self hakiosSetSampler:sampler atIndex:index vertex:NO]; }

- (void)setVertexSamplerState:(id)sampler lodMinClamp:(float)lodMinClamp lodMaxClamp:(float)lodMaxClamp atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	[self setVertexSamplerState:hm_clamped_sampler(sampler, lodMinClamp, lodMaxClamp) atIndex:index];
}

- (void)setFragmentSamplerState:(id)sampler lodMinClamp:(float)lodMinClamp lodMaxClamp:(float)lodMaxClamp atIndex:(NSUInteger)index
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	[self setFragmentSamplerState:hm_clamped_sampler(sampler, lodMinClamp, lodMaxClamp) atIndex:index];
}

- (void)setVertexTextures:(const id *)textures withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setVertexTexture:textures[i] atIndex:range.location + i];
	}
}

- (void)setFragmentTextures:(const id *)textures withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setFragmentTexture:textures[i] atIndex:range.location + i];
	}
}

- (void)setVertexSamplerStates:(const id *)samplers withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setVertexSamplerState:samplers[i] atIndex:range.location + i];
	}
}

- (void)setFragmentSamplerStates:(const id *)samplers withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setFragmentSamplerState:samplers[i] atIndex:range.location + i];
	}
}

- (void)setVertexSamplerStates:(const id *)samplers lodMinClamps:(const float *)lodMinClamps lodMaxClamps:(const float *)lodMaxClamps withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setVertexSamplerState:samplers[i] lodMinClamp:lodMinClamps[i] lodMaxClamp:lodMaxClamps[i] atIndex:range.location + i];
	}
}

- (void)setFragmentSamplerStates:(const id *)samplers lodMinClamps:(const float *)lodMinClamps lodMaxClamps:(const float *)lodMaxClamps withRange:(NSRange)range
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	for (NSUInteger i = 0; i < range.length; i++) {
		[self setFragmentSamplerState:samplers[i] lodMinClamp:lodMinClamps[i] lodMaxClamp:lodMaxClamps[i] atIndex:range.location + i];
	}
}

/* The SPI that binds a texture and its sampler in one message (QuartzCore's image passes send it): the two public
 * setters, each with its own index, as the selector's words say */
- (void)setFragmentTexture:(id)texture atTextureIndex:(NSUInteger)textureIndex samplerState:(id)sampler atSamplerIndex:(NSUInteger)samplerIndex
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	[self setFragmentTexture:texture atIndex:textureIndex];
	[self setFragmentSamplerState:sampler atIndex:samplerIndex];
}

- (void)setVertexTexture:(id)texture atTextureIndex:(NSUInteger)textureIndex samplerState:(id)sampler atSamplerIndex:(NSUInteger)samplerIndex
{
	HMT(HMT_BIND, _commandBuffer);   /* (redfin hm-trace) */
	[self setVertexTexture:texture atIndex:textureIndex];
	[self setVertexSamplerState:sampler atIndex:samplerIndex];
}

/* --- rasterizer state: what step one fixes, said once when asked to change --- */

/* Culling and the front face: the pass struct's CULL_MODE and WINDING, which every draw after reads (hakios-metal's
 * GRAS_SU_CNTL; which winding FRONT_CW is was measured on the phone, probe 9cu) */
- (void)setCullMode:(MTLCullMode)cullMode
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_pass.cull_mode = (unsigned)cullMode;
}

- (void)setFrontFacingWinding:(MTLWinding)winding
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_frontFacingWinding = winding;
	_pass.winding = (unsigned)winding;
}

- (void)setTriangleFillMode:(MTLTriangleFillMode)fillMode
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_pass.fill_mode = (unsigned)fillMode;   /* (GPU-44; the core refuses a number past Lines) */
}

- (void)setDepthClipMode:(MTLDepthClipMode)mode
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_pass.depth_clamp = mode == MTLDepthClipModeClamp;   /* (GPU-44) */
}

/* (GPU-44) Metal's own SPI, which SpriteKit, VectorKit and VFX send for lines wider than a pixel (AGX: a float, kept) */
- (void)setLineWidth:(float)width
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_pass.line_width = width;
}

/* The depth test each later draw runs (nil: Metal's default, no test). A foreign object fails the next draw by name;
 * a test with no depth attachment is hakios-metal's refusal at the draw. */
- (void)setDepthStencilState:(id)state
{
	HMT(HMT_PSO, _commandBuffer);   /* (redfin hm-trace) */
	if (state == nil) {
		_pass.depth_state_set = 0;
		_pass.stencil_state_set = 0;
		return;
	}
	if (![state isKindOfClass:[HakiosMetalDepthStencilState class]]) {
		hm_print("refused: a depth/stencil state that is a %s, not one of this device's; the next draw is failed\n", class_getName(object_getClass(state)));
		snprintf(_refused, sizeof(_refused), "a depth/stencil state that is not this device's was bound");
		return;
	}
	_pass.depth_state_set = 1;
	_pass.depth_compare = [(HakiosMetalDepthStencilState *)state hakiosDepthCompare];
	_pass.depth_write = [(HakiosMetalDepthStencilState *)state hakiosDepthWrite] ? 1 : 0;
	/* Metal ignores the stencil half on a pass with no stencil attachment; so does this, rather than fail the draw */
	_pass.stencil_state_set = [(HakiosMetalDepthStencilState *)state hakiosStencil] && _pass.stencil != NULL;
	_pass.stencil_front = *[(HakiosMetalDepthStencilState *)state hakiosStencilFront];
	_pass.stencil_back = *[(HakiosMetalDepthStencilState *)state hakiosStencilBack];
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		uint32_t a[6] = {_pass.depth_compare, (uint32_t)_pass.depth_write, (uint32_t)_pass.stencil_state_set,
				 (uint32_t)_pass.cull_mode, (uint32_t)_frontFacingWinding, 0};
		hakios_metal_framecap_cb_event([self hakiosCb], 25, 0, 0, 0, 0, a, NULL, NULL, NULL, 0);
	}
}

/* the blend colour is the encoder's state each later draw reads (the BlendColor / BlendAlpha factors) */
- (void)setBlendColorRed:(float)red green:(float)green blue:(float)blue alpha:(float)alpha
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_pass.blend_color[0] = red;
	_pass.blend_color[1] = green;
	_pass.blend_color[2] = blue;
	_pass.blend_color[3] = alpha;
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		uint32_t a[6] = {1u, 0, 0, 0, 0, 0};
		memcpy(&a[1], &red, 4);
		memcpy(&a[2], &green, 4);
		memcpy(&a[3], &blue, 4);
		memcpy(&a[4], &alpha, 4);
		hakios_metal_framecap_cb_event([self hakiosCb], 24, 0, 0, 0, 0, a, NULL, NULL, NULL, 0);
	}
}

/* inert given the fixed state, each said once: there is no depth and no stencil, so a depth bias or a stencil reference
 * changes nothing a draw here could show */

- (void)setDepthBias:(float)depthBias slopeScale:(float)slopeScale clamp:(float)clamp
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	/* (redfin hm-int5) kept for each later draw; the core applies it with a depth attachment (HM_DEPTH_BIAS) */
	_pass.depth_bias = depthBias;
	_pass.depth_slope_scale = slopeScale;
	_pass.depth_bias_clamp = clamp;
}

/* the references each later draw compares against (Metal's are 32 bits; the plane is 8, and the test reads the low 8) */
- (void)setStencilReferenceValue:(uint32_t)value
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_pass.stencil_front_reference = value & 0xff;
	_pass.stencil_back_reference = value & 0xff;
}

- (void)setStencilFrontReferenceValue:(uint32_t)front backReferenceValue:(uint32_t)back
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_pass.stencil_front_reference = front & 0xff;
	_pass.stencil_back_reference = back & 0xff;
}

/* the draws after this count into the pass's visibility result buffer at OFFSET (hakios-metal checks the mode, the
 * buffer and the offset at each draw, and refuses by name) */
- (void)setVisibilityResultMode:(MTLVisibilityResultMode)mode offset:(NSUInteger)offset
{
	HMT(HMT_STATE, _commandBuffer);   /* (redfin hm-trace) */
	_pass.visibility_mode = (unsigned)mode;
	_pass.visibility_offset = offset;
}

- (void)setVertexAmplificationCount:(NSUInteger)count viewMappings:(const MTLVertexAmplificationViewMapping *)mappings
{
	(void)mappings;
	if (count > 1) {
		hm_print("refused: vertex amplification count %lu; profile 0 amplifies nothing; the next draw is failed\n", (unsigned long)count);
		snprintf(_refused, sizeof(_refused), "vertex amplification count %lu is not served", (unsigned long)count);
	}
}

/* --- store actions set during the pass (Metal allows them when the descriptor said Unknown) --- */

- (void)setColorStoreAction:(MTLStoreAction)action atIndex:(NSUInteger)index
{
	BOOL resolves = action == MTLStoreActionMultisampleResolve || action == MTLStoreActionStoreAndMultisampleResolve;
	unsigned store;

	if (index >= 8 || (index == 0 ? _pass.color0 == NULL : _pass.more[index - 1].texture == NULL)) {
		hm_print("refused: a store action for colour attachment %lu, which this pass does not have; the next draw is failed\n", (unsigned long)index);
		snprintf(_refused, sizeof(_refused), "a store action for colour attachment %lu, which the pass does not have", (unsigned long)index);
		return;
	}
	if ((action != MTLStoreActionStore && action != MTLStoreActionDontCare && action != MTLStoreActionUnknown && !resolves) ||
	    (resolves && _resolveTo[index] == nil && !hm_ms_substituted(self, index))) {   /* (ws-hm-camfix) */
		hm_print("refused: colour store action %lu at %lu%s; Store, DontCare and a resolve into the pass's resolveTexture are served; the next "
			 "draw is failed\n", (unsigned long)action, (unsigned long)index, resolves ? " with no resolveTexture" : "");
		snprintf(_refused, sizeof(_refused), "colour store action %lu at %lu is not served", (unsigned long)action, (unsigned long)index);
		return;
	}
	if (resolves && hm_ms_substituted(self, index)) {   /* (ws-hm-camfix) drawn into the resolve target already: a Store */
		action = MTLStoreActionStore;
		resolves = NO;
	}
	if (_hmStandin && index == 0) {   /* (GPU-46) stored for the copy, which happens or does not */
		_resolving[0] = action != MTLStoreActionDontCare;
		return;
	}
	_resolving[index] = resolves;
	store = action == MTLStoreActionMultisampleResolve ? (unsigned)MTLStoreActionDontCare
	      : action == MTLStoreActionStoreAndMultisampleResolve || action == MTLStoreActionUnknown ? (unsigned)MTLStoreActionStore : (unsigned)action;
	if (index == 0) {
		_pass.store_action = store;
	} else {
		_pass.more[index - 1].store_action = store;
	}
}

- (void)setDepthStoreAction:(MTLStoreAction)action
{
	if (_pass.depth == NULL) {
		HM_ONCE("a depth store action (%lu) was set on a pass with no depth attachment; nothing to store\n", (unsigned long)action);
		return;
	}
	/* (GPU-44) a resolve happens at -endEncoding, off the samples in memory; without a texture for it there is none, as the
	 * pass descriptor's reading has it (the stand-in of one sample is drawn into the resolve texture itself) */
	const BOOL resolves = action == MTLStoreActionMultisampleResolve || action == MTLStoreActionStoreAndMultisampleResolve;

	_depthResolving = resolves && _depthResolveTo != nil;
	_pass.depth_store_action = resolves || action == MTLStoreActionUnknown ? (unsigned)MTLStoreActionStore : (unsigned)action;
}

- (void)setStencilStoreAction:(MTLStoreAction)action
{
	if (_pass.stencil == NULL) {
		HM_ONCE("a stencil store action (%lu) was set on a pass with no stencil attachment; nothing to store\n", (unsigned long)action);
		return;
	}
	const BOOL resolves = action == MTLStoreActionMultisampleResolve || action == MTLStoreActionStoreAndMultisampleResolve;

	_stencilResolving = resolves && _stencilResolveTo != nil;
	_pass.stencil_store_action = resolves || action == MTLStoreActionUnknown ? (unsigned)MTLStoreActionStore : (unsigned)action;
}

- (void)setColorStoreActionOptions:(MTLStoreActionOptions)options atIndex:(NSUInteger)index
{
	HM_ONCE("colour store action options %#lx at index %lu; one sample here, no custom sample positions to keep\n", (unsigned long)options, (unsigned long)index);
}

- (void)setDepthStoreActionOptions:(MTLStoreActionOptions)options
{
	HM_ONCE("depth store action options %#lx on a pass with no depth attachment\n", (unsigned long)options);
}

- (void)setStencilStoreActionOptions:(MTLStoreActionOptions)options
{
	HM_ONCE("stencil store action options %#lx on a pass with no stencil attachment\n", (unsigned long)options);
}

/* --- the draws --- */

/*
 * One whole pass of hakios-metal's per call (begin, the state, the draw, the flushes that put the colour in memory): the
 * C interface's shape, chosen over a pass object because the private tree measured 41 us of fixed cost per draw and
 * nothing here yet draws more than once per pass. In sysmem mode Load and DontCare are the same thing (the RB writes the
 * memory as it draws, there is no tile to load into). A Clear belongs to the pass, not to each draw: the first draw
 * carries it (hakios-metal fills the attachment with the 2D engine before that draw), and once it is recorded the
 * stored action becomes Load, so a second draw does not wipe the first; an encoder that ends with the Clear unspent
 * records it alone at -endEncoding. hakios-metal judges the rest -- the program against the attachment's format, the primitive,
 * a zero vertex count, an instance count other than 1, a viewport or scissor outside the target, the buffer tables (step
 * one: empty) -- and refuses by name; the command buffer then ends in error with that sentence, printed here as well.
 */
- (void)hakiosDraw:(MTLPrimitiveType)primitive vertexStart:(NSUInteger)start vertexCount:(NSUInteger)count instanceCount:(NSUInteger)instances
{
	[self hakiosDraw:primitive vertexStart:start vertexCount:count instanceCount:instances indexBuffer:nil indexType:MTLIndexTypeUInt16
	     indexOffset:0 baseVertex:0 baseInstance:0];
}

/* the fragment constants each program was linked with, for the trace's lines (metal_trace, metal_skip) */
static NSMutableDictionary *hm_program_constants;

void
hm_note_constants(const void *program, NSString *constants)
{
	@synchronized ([NSMutableDictionary class]) {
		if (hm_program_constants == nil) hm_program_constants = [[NSMutableDictionary alloc] init];
		[hm_program_constants setObject:constants forKey:[NSValue valueWithPointer:program]];
	}
}

static NSString *
hm_constants_of(const void *program)
{
	@synchronized ([NSMutableDictionary class]) {
		NSString *c = [hm_program_constants objectForKey:[NSValue valueWithPointer:program]];
		return c != nil ? c : @"";
	}
}

/* boot-arg metal_trace=1: each kind of draw said once -- its program, its target and the textures it samples -- so that
 * a wrong picture can be traced to the pass that made it. Off by default: a boot draws thousands. */
BOOL
hm_tracing(void)
{
	static int on = -1;

	if (on < 0) {
		char args[1024] = "";
		size_t size = sizeof(args) - 1;

		on = sysctlbyname("kern.bootargs", args, &size, NULL, 0) == 0 && strstr(args, "metal_trace=1") != NULL;
	}
	return on == 1;
}

/* boot-arg metal_skip=WORD (a diagnostic, beside metal_trace): a draw whose trace line holds WORD, its spaces written
 * as '_', is not drawn -- to find which kind of draw makes a part of the picture by taking it away */
static const char *
hm_skip_word(void)
{
	static char word[128];
	static int read;

	if (!read) {
		char args[1024] = "";
		size_t size = sizeof(args) - 1;
		const char *at;

		read = 1;
		if (sysctlbyname("kern.bootargs", args, &size, NULL, 0) == 0 && (at = strstr(args, "metal_skip=")) != NULL) {
			at += strlen("metal_skip=");
			for (size_t i = 0; i + 1 < sizeof(word) && at[i] != '\0' && at[i] != ' '; i++) {
				word[i] = at[i] == '_' ? ' ' : at[i];
			}
		}
	}
	return word[0] != '\0' ? word : NULL;
}

/* boot-arg metal_dump=cfg:NAME (a diagnostic): for draws whose program's name holds NAME, the first 128 bytes of each
 * fragment buffer, each content once (40 at most). An uber shader's loops run as many times as its configuration's bytes
 * say, so what one of its draws costs is in this buffer, not in its code */
void
hm_dump_config(const char *program, hakios_metal_buffer *const *buffers, const uint64_t *offsets, unsigned count)
{
	static char name[64];
	static int state = -1;
	static NSMutableSet *seen;

	if (state < 0) {
		char args[1024] = {0};
		size_t size = sizeof(args) - 1;
		const char *at;

		state = 0;
		if (sysctlbyname("kern.bootargs", args, &size, NULL, 0) == 0 && (at = strstr(args, "metal_dump=cfg:")) != NULL) {
			at += strlen("metal_dump=cfg:");
			for (size_t i = 0; i + 1 < sizeof(name) && at[i] != '\0' && at[i] != ' '; i++) name[i] = at[i];
			state = name[0] != '\0';
			seen = [[NSMutableSet alloc] init];
		}
	}
	if (state != 1 || program == NULL || strstr(program, name) == NULL || [seen count] >= 40) return;
	for (unsigned i = 0; i < count; i++) {
		if (buffers[i] == NULL) continue;
		const uint8_t *bytes = (const uint8_t *)hakios_metal_buffer_contents(buffers[i]);
		const uint64_t length = hakios_metal_buffer_length(buffers[i]);
		if (bytes == NULL || offsets[i] >= length) continue;
		const uint64_t n = length - offsets[i] < 128 ? length - offsets[i] : 128;
		char hex[2 * 128 + 1];
		for (uint64_t k = 0; k < n; k++) snprintf(hex + 2 * k, 3, "%02x", bytes[offsets[i] + k]);
		NSString *key = [NSString stringWithFormat:@"%u:%s", i, hex];
		if ([seen containsObject:key]) continue;
		[seen addObject:key];
		hm_print("cfg: %s fragment buffer %u (%llu bytes from %llu): %s\n", program, i, (unsigned long long)(length - offsets[i]),
			 (unsigned long long)offsets[i], hex);
	}
}

/*
 * YES for a draw of luma_boost, unless boot-arg metal_luma_boost=1. A library that has its own (an iOS 17
 * QuartzCore's, CA_QC_METALLIB off a Mac: the colour already drawn, by framebuffer fetch, through a LUT) gets it
 * drawn as a full-screen pass at 1.5 ms a draw, 83% of the GPU's timed passes (logs/224205-run.log,
 * metal_fps=draws); its stand-in there, inplace_copy, stores through texture 3 as an image, which a draw cannot
 * (logs/225648-run.log: backboardd aborted). The picture as it is -- what inplace_copy stands for -- is the draw
 * left out.
 */
static BOOL
hm_luma_boost_left_out(const char *program)
{
	static int keep = -1;

	if (program == NULL || strstr(program, "+luma_boost_l") == NULL) {
		return NO;
	}
	if (keep < 0) {
		char args[1024] = "";
		size_t size = sizeof(args) - 1;

		keep = sysctlbyname("kern.bootargs", args, &size, NULL, 0) == 0 && strstr(args, "metal_luma_boost=1") != NULL;
		HM_ONCE("luma_boost: %s (metal_luma_boost=1 or the luma-boost knob draws it)\n", keep ? "drawn" : "left out, the picture as it is");
	}
	if (hm_plugin_luma_boost()) {
		HM_ONCE("luma_boost: drawn (the luma-boost knob is on)\n");
		return NO;
	}
	{   /* (redfin hm-int2) the dispatcher's knob, its value now */
		static volatile int *knob = (volatile int *)-1;

		if (knob == (volatile int *)-1) {
			const char *a = getenv("HM_LUMA_KNOB");

			knob = a != NULL ? (volatile int *)(uintptr_t)strtoull(a, NULL, 16) : NULL;
		}
		if (knob != NULL && *knob) {
			HM_ONCE("luma_boost: drawn (the luma-boost knob is on)\n");
			return NO;
		}
	}
	return !keep;
}

/* YES when the draw is to be left out (metal_skip); prints the kind once when tracing */
static BOOL
hm_trace_draw(const void *which, const char *program, const struct hakios_metal_render_pass *pass, hakios_metal_texture *const *textures, unsigned count,
	      unsigned primitive, unsigned blend)
{
	static NSMutableSet *seen;
	static unsigned printed;
	NSMutableString *line;
	const char *skip = hm_skip_word();
	BOOL skipped;

	if (!hm_tracing() && skip == NULL) {
		return NO;
	}
	line = [NSMutableString stringWithFormat:@"%s (%p fc%@) prim %u into %ux%u fmt %u load %u%s%s", program, which, hm_constants_of(which), primitive,
		pass->color0 != NULL ? hakios_metal_texture_width(pass->color0) : 0, pass->color0 != NULL ? hakios_metal_texture_height(pass->color0) : 0,
		pass->color0 != NULL ? hakios_metal_texture_format(pass->color0) : 0, pass->load_action,
		pass->color0 != NULL && hakios_metal_texture_iosurface(pass->color0) != 0 ? " (surface)" : "", blend ? " blend" : ""];
	for (unsigned i = 0; i < count; i++) {
		if (textures[i] == NULL) continue;
		[line appendFormat:@" t%u=%ux%u fmt %u%s", i, hakios_metal_texture_width(textures[i]), hakios_metal_texture_height(textures[i]),
			hakios_metal_texture_format(textures[i]), hakios_metal_texture_iosurface(textures[i]) != 0 ? " (surface)" : ""];
	}
	skipped = skip != NULL && strstr([line UTF8String], skip) != NULL;
	if (!hm_tracing() || printed >= 3000) {
		return skipped;
	}
	@synchronized ([NSMutableSet class]) {
		if (seen == nil) seen = [[NSMutableSet alloc] init];
		if ([seen containsObject:line]) return skipped;
		[seen addObject:line];
		printed++;
	}
	hm_print("trace: %s%s\n", [line UTF8String], skipped ? " (skipped)" : "");
	return skipped;
}

/* the draws in one: INDEX_BUFFER non-nil is an indexed draw (COUNT its indices, START unread); timed for metal_fps */
- (void)hakiosDraw:(MTLPrimitiveType)primitive vertexStart:(NSUInteger)start vertexCount:(NSUInteger)count instanceCount:(NSUInteger)instances
       indexBuffer:(id)indexBuffer indexType:(MTLIndexType)indexType indexOffset:(NSUInteger)indexOffset baseVertex:(NSInteger)baseVertex
      baseInstance:(NSUInteger)baseInstance
{
	const double began = hm_fps_on() ? hm_now() : 0;
	uint64_t tpidr = 0;

	if (began != 0) __asm__ volatile("mrs %0, TPIDR_EL0" : "=r"(tpidr));   /* (the processor number: set_thread_registers, cswitch.s) */
	if (began != 0 && hm_sampling()) {
		static dispatch_once_t once;
		dispatch_once(&once, ^{
			pthread_t th;
			pthread_create(&th, NULL, hm_sampler, NULL);
		});
		hm_sample_thread = mach_thread_self();
	}
	[self hakiosDrawOnce:primitive vertexStart:start vertexCount:count instanceCount:instances indexBuffer:indexBuffer indexType:indexType
		 indexOffset:indexOffset baseVertex:baseVertex baseInstance:baseInstance];
	if (began != 0 && hm_sampling()) {
		const mach_port_t me = hm_sample_thread;
		hm_sample_thread = 0;
		mach_port_deallocate(mach_task_self(), me);
	}
	if (began != 0) hm_fps_drew(hm_now() - began, (unsigned)(tpidr & 0xfff));
	if (began != 0) hm_fps_set_last_tpidr(tpidr);
}

- (void)hakiosDrawOnce:(MTLPrimitiveType)primitive vertexStart:(NSUInteger)start vertexCount:(NSUInteger)count instanceCount:(NSUInteger)instances
	   indexBuffer:(id)indexBuffer indexType:(MTLIndexType)indexType indexOffset:(NSUInteger)indexOffset baseVertex:(NSInteger)baseVertex
	  baseInstance:(NSUInteger)baseInstance
{
	hakios_metal_cb *cb = [self hakiosCb];
	int drawn;
	/* an indirect draw's buffer, taken here so that no return below leaves it for the next draw */
	id indirectArgs = _indirectArgs;
	NSUInteger indirectOffset = _indirectOffset;
	_indirectArgs = nil;
	if (_pipeline == nil) {
		hm_print("refused: a draw with no render pipeline state; the command buffer is failed\n");
		hakios_metal_cb_refuse(cb, "a draw with no render pipeline state");
		return;
	}
	if (_refused[0] != '\0') {
		hm_print("refused: this draw, because %s; the command buffer is failed\n", _refused);
		hakios_metal_cb_refuse(cb, _refused);
		return;
	}
	hakios_metal_buffer **vs = _hmVsH, **fs = _hmFsH;
	hakios_metal_texture **fsTex = _hmFsTexH, **vsTex = _hmVsTexH;
	hakios_metal_sampler **fsSamp = _hmFsSampH, **vsSamp = _hmVsSampH;
	if (!(_hmFast && !(_hmHooks & 8))) {   /* (GPU-36) slow-path scratch only when _hmFast off or timeline active */
		static __thread hakios_metal_buffer *vsArr[HM_MAX_BUFFERS], *fsArr[HM_MAX_BUFFERS];
		static __thread hakios_metal_texture *fsTexArr[HM_MAX_TEXTURES], *vsTexArr[HM_MAX_TEXTURES];
		static __thread hakios_metal_sampler *fsSampArr[HM_MAX_SAMPLERS], *vsSampArr[HM_MAX_SAMPLERS];
		vs = vsArr, fs = fsArr, fsTex = fsTexArr, vsTex = vsTexArr, fsSamp = fsSampArr, vsSamp = vsSampArr;
	for (unsigned i = 0; i < _vsHighest; i++) {
		vs[i] = _vsBuffers[i] != nil ? [_vsBuffers[i] hakiosBuffer] : NULL;
	}
	for (unsigned i = 0; i < _fsHighest; i++) {
		fs[i] = _fsBuffers[i] != nil ? [_fsBuffers[i] hakiosBuffer] : NULL;
	}
	for (unsigned i = 0; i < _fsHighestTexture; i++) {
		fsTex[i] = _fsTextures[i] != nil ? [_fsTextures[i] hakiosSampledTexture] : NULL;
		if (_fsTextures[i] != nil && hm_timeline_on()) {
			unsigned kind = [_fsTextures[i] hakiosStorageKind];
			const unsigned origin = hakios_metal_texture_origin([_fsTextures[i] hakiosTexture]);
			if (origin == 2) kind = 2;   /* (over a buffer's rows: counted where managed was, which iOS has not) */
			if (origin == 3) kind = 5;   /* (compressed) */
			const double bytes = 4.0 * [_fsTextures[i] width] * [_fsTextures[i] height];
			if (kind < 6 && bytes >= 65536) {
				hm_fps_note_sampled(kind, origin, (unsigned)[_fsTextures[i] width], (unsigned)[_fsTextures[i] height], bytes);
			}
		}
	}
	for (unsigned i = 0; i < _fsHighestSampler; i++) {
		fsSamp[i] = _fsSamplers[i] != nil ? [_fsSamplers[i] hakiosSampler] : NULL;
	}
	for (unsigned i = 0; i < _vsHighestTexture; i++) {
		vsTex[i] = _vsTextures[i] != nil ? [_vsTextures[i] hakiosSampledTexture] : NULL;
	}
	for (unsigned i = 0; i < _vsHighestSampler; i++) {
		vsSamp[i] = _vsSamplers[i] != nil ? [_vsSamplers[i] hakiosSampler] : NULL;
	}
	}   /* (ws-hm-plugcpu) */
	if (__builtin_expect(_vsHighestTexture != 0 || _vsHighestSampler != 0 || _vsTexSent, 0)) {
		_vsTexSent = (_vsHighestTexture != 0 || _vsHighestSampler != 0);
		hakios_metal_cb_set_vertex_textures(cb, vsTex, _vsHighestTexture, vsSamp, _vsHighestSampler);
	}
	const double specT0 = __builtin_expect(hakios_metal_framecap_active(), 0) ? hm_now() : 0.0;
	hakios_metal_program *program = [_pipeline hakiosProgramFor:fs offsets:_fsOffsets count:_fsHighest
							  vsBuffers:vs vsOffsets:_vsOffsets vsCount:_vsHighest
							offscreenRT:_hmOffscreenRT
							 syncUsedMs:(_commandBuffer != nil ? &_commandBuffer->_hmSpecSyncMs : NULL)];
	if (__builtin_expect(specT0 != 0.0 && program != NULL, 0)) {
		const double dtNs = (hm_now() - specT0) * 1e9;
		if (program != [_pipeline hakiosProgram]) {
			const uint64_t spid = (uint64_t)(uintptr_t)program;
			hakios_metal_framecap_cb_pipeline(cb, spid, 0u, hakios_metal_program_name(program), program, NULL, 0u);
		}
		if (dtNs > 5000.0) {
			uint32_t sa[6] = {0, 0, 0, 0, (uint32_t)(dtNs / 1000.0), program != [_pipeline hakiosProgram] ? 0u : 1u};
			hakios_metal_framecap_cb_event(cb, 60, 2, (uint64_t)(uintptr_t)_pipeline, (1u << 10),
						       (uint64_t)dtNs, sa, hakios_metal_program_name(program), "spec_wait", NULL, 0);
		}
	}
	if (program == NULL) {   /* (redfin hmv7) an uber shader that may not run as it is, and no specialisation for this draw */
		return;
	}

	if (!_hmFast || (_hmHooks & 4)) hm_dump_config(hakios_metal_program_name(program), fs, _fsOffsets, _fsHighest);   /* (ws-hm-plugcpu) */
	if ((!_hmFast || (_hmHooks & 2)) &&   /* (ws-hm-plugcpu) */
	    hm_trace_draw([_pipeline hakiosProgram], hakios_metal_program_name([_pipeline hakiosProgram]), &_pass, fsTex, _fsHighestTexture, (unsigned)primitive, 0)) {
		return;
	}
	if ((!_hmFast || _hmPipeLuma) && hm_luma_boost_left_out(hakios_metal_program_name([_pipeline hakiosProgram]))) {   /* (ws-hm-plugcpu) */
		return;
	}
	if (indexBuffer != nil && ![indexBuffer isKindOfClass:[HakiosMetalBuffer class]]) {
		hm_print("refused: an indexed draw from a %s, not a buffer of this device; the command buffer is failed\n", class_getName(object_getClass(indexBuffer)));
		hakios_metal_cb_refuse(cb, "an indexed draw from a buffer that is not this device's");
		return;
	}
	/* a word this encoder has not counted into yet starts from zero: Metal's result is the pass's count */
	if (_pass.visibility_mode != 0) {
		if (_visibilityCounted == nil) _visibilityCounted = [[NSMutableIndexSet alloc] init];
		_pass.visibility_reset = ![_visibilityCounted containsIndex:(NSUInteger)(_pass.visibility_offset / 8)];
	}
	if (indirectArgs != nil) {
		if (![indirectArgs isKindOfClass:[HakiosMetalBuffer class]]) {
			hm_print("refused: an indirect draw whose arguments are in a %s, not a buffer of this device; the command buffer is failed\n",
				 class_getName(object_getClass(indirectArgs)));
			hakios_metal_cb_refuse(cb, "an indirect draw's arguments in a buffer that is not this device's");
			return;
		}
		hakios_metal_cb_set_indirect(cb, [(HakiosMetalBuffer *)indirectArgs hakiosBuffer], (uint64_t)indirectOffset);
	}
	if (__builtin_expect(_viewportCount > 1, 0)) {   /* (GPU-44) for a vertex function that names one of them */
		hakios_metal_cb_set_viewports(cb, _viewports, _viewportCount, _scissorCount > 1 ? _scissors : _hasScissor ? &_scissor : NULL,
					      _scissorCount > 1 ? _scissorCount : _hasScissor ? 1 : 0);
	}
	const double coreBegan = hm_fps_on() ? hm_now() : 0;
	if (indexBuffer != nil) {
		drawn = hakios_metal_cb_draw_indexed(cb, program, &_pass, _hasViewport ? &_viewport : NULL, _hasScissor ? &_scissor : NULL,
						     (unsigned)primitive, (unsigned)count, (unsigned)indexType, [(HakiosMetalBuffer *)indexBuffer hakiosBuffer],
						     (uint64_t)indexOffset, (unsigned)instances, (int)baseVertex, (unsigned)baseInstance, vs, _vsOffsets, _vsHighest, fs,
						     _fsOffsets, _fsHighest, fsTex, _fsHighestTexture, fsSamp, _fsHighestSampler);
	} else {
		drawn = hakios_metal_cb_draw3(cb, program, &_pass, _hasViewport ? &_viewport : NULL, _hasScissor ? &_scissor : NULL,
					      (unsigned)primitive, (unsigned)start, (unsigned)count, (unsigned)instances, (unsigned)baseInstance,
					      vs, _vsOffsets, _vsHighest, fs, _fsOffsets, _fsHighest, fsTex, _fsHighestTexture, fsSamp, _fsHighestSampler);
	}
	if (coreBegan != 0) hm_fps_core(hm_now() - coreBegan);
	if (drawn == 0 && _pass.visibility_mode != 0) {
		[_visibilityCounted addIndex:(NSUInteger)(_pass.visibility_offset / 8)];
	}
	if (drawn != 0) {
		hm_print("refused: a draw of %s, primitive %lu, %lu vertices from %lu, %lu instance(s), load %u store %u, %u vertex and %u fragment "
			 "buffer slots: %s [%s]\n", hakios_metal_program_name([_pipeline hakiosProgram]), (unsigned long)primitive, (unsigned long)count,
			 (unsigned long)start, (unsigned long)instances, _pass.load_action, _pass.store_action, _vsHighest, _fsHighest, hakios_metal_error(), hm_ca_info_of([_pipeline hakiosProgram]));   /* (redfin hmvar) */
		hakios_metal_cb_refuse(cb, hakios_metal_error());
		return;
	}
	_hmDraws++;
	hm_spend_clears(&_pass);   /* the fills are recorded: the pass's later draws load what they left */
}

- (void)drawPrimitives:(MTLPrimitiveType)primitive vertexStart:(NSUInteger)start vertexCount:(NSUInteger)count
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	[self hakiosDraw:primitive vertexStart:start vertexCount:count instanceCount:1];
}

- (void)drawPrimitives:(MTLPrimitiveType)primitive vertexStart:(NSUInteger)start vertexCount:(NSUInteger)count instanceCount:(NSUInteger)instances
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	[self hakiosDraw:primitive vertexStart:start vertexCount:count instanceCount:instances];
}

- (void)drawPrimitives:(MTLPrimitiveType)primitive vertexStart:(NSUInteger)start vertexCount:(NSUInteger)count instanceCount:(NSUInteger)instances
	  baseInstance:(NSUInteger)baseInstance
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	[self hakiosDraw:primitive vertexStart:start vertexCount:count instanceCount:instances indexBuffer:nil indexType:MTLIndexTypeUInt16
	     indexOffset:0 baseVertex:0 baseInstance:baseInstance];
}

/* Indirect, patch and mesh draws: each is refused by name AND fails the command buffer at once, because a draw that
 * vanishes without a word is the worst outcome available (the compute encoder's indirect dispatch rule). Indirect ones
 * need a grid read by the GPU, patches the tessellation stages (HS/DS off here), mesh draws the object/mesh stages. */
- (void)hakiosRefuseDraw:(SEL)sel what:(const char *)what
{
	hm_refusal(self, sel, what);
	hakios_metal_cb_refuse([self hakiosCb], "a draw of a kind that is not served (indexed, indirect, patches or mesh)");
}

/* Indexed draws: hakios-metal's 7-word CP_DRAW_INDX_OFFSET with Metal's primitive restart; it refuses by name what it
 * does not serve (a negative base vertex, an offset that is not a multiple of the index size) */
- (void)drawIndexedPrimitives:(MTLPrimitiveType)primitive indexCount:(NSUInteger)indexCount indexType:(MTLIndexType)indexType
		  indexBuffer:(id)indexBuffer indexBufferOffset:(NSUInteger)indexBufferOffset
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	if (indexBuffer == nil) {
		hm_print("refused: an indexed draw with no index buffer; the command buffer is failed\n");
		hakios_metal_cb_refuse([self hakiosCb], "an indexed draw with no index buffer");
		return;
	}
	[self hakiosDraw:primitive vertexStart:0 vertexCount:indexCount instanceCount:1 indexBuffer:indexBuffer indexType:indexType
	     indexOffset:indexBufferOffset baseVertex:0 baseInstance:0];
}

- (void)drawIndexedPrimitives:(MTLPrimitiveType)primitive indexCount:(NSUInteger)indexCount indexType:(MTLIndexType)indexType
		  indexBuffer:(id)indexBuffer indexBufferOffset:(NSUInteger)indexBufferOffset instanceCount:(NSUInteger)instances
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	if (indexBuffer == nil) {
		hm_print("refused: an indexed draw with no index buffer; the command buffer is failed\n");
		hakios_metal_cb_refuse([self hakiosCb], "an indexed draw with no index buffer");
		return;
	}
	[self hakiosDraw:primitive vertexStart:0 vertexCount:indexCount instanceCount:instances indexBuffer:indexBuffer indexType:indexType
	     indexOffset:indexBufferOffset baseVertex:0 baseInstance:0];
}

- (void)drawIndexedPrimitives:(MTLPrimitiveType)primitive indexCount:(NSUInteger)indexCount indexType:(MTLIndexType)indexType
		  indexBuffer:(id)indexBuffer indexBufferOffset:(NSUInteger)indexBufferOffset instanceCount:(NSUInteger)instances
		   baseVertex:(NSInteger)baseVertex baseInstance:(NSUInteger)baseInstance
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	if (indexBuffer == nil) {
		hm_print("refused: an indexed draw with no index buffer; the command buffer is failed\n");
		hakios_metal_cb_refuse([self hakiosCb], "an indexed draw with no index buffer");
		return;
	}
	[self hakiosDraw:primitive vertexStart:0 vertexCount:indexCount instanceCount:instances indexBuffer:indexBuffer indexType:indexType
	     indexOffset:indexBufferOffset baseVertex:baseVertex baseInstance:baseInstance];
}

/* Indirect draws: the counts, starts and bases are read by the GPU as it runs the draw (CP_DRAW_INDIRECT_MULTI), so
 * the counts handed on here are placeholders the core does not read */
- (void)drawIndexedPrimitives:(MTLPrimitiveType)primitive indexType:(MTLIndexType)indexType indexBuffer:(id)indexBuffer
	    indexBufferOffset:(NSUInteger)indexBufferOffset indirectBuffer:(id)indirectBuffer indirectBufferOffset:(NSUInteger)indirectBufferOffset
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	if (indexBuffer == nil || indirectBuffer == nil) {
		hm_print("refused: an indirect indexed draw with no %s; the command buffer is failed\n", indexBuffer == nil ? "index buffer" : "argument buffer");
		hakios_metal_cb_refuse([self hakiosCb], "an indirect indexed draw with a buffer missing");
		return;
	}
	_indirectArgs = indirectBuffer;
	_indirectOffset = indirectBufferOffset;
	[self hakiosDraw:primitive vertexStart:0 vertexCount:1 instanceCount:1 indexBuffer:indexBuffer indexType:indexType
	     indexOffset:indexBufferOffset baseVertex:0 baseInstance:0];
}

- (void)drawPrimitives:(MTLPrimitiveType)primitive indirectBuffer:(id)indirectBuffer indirectBufferOffset:(NSUInteger)indirectBufferOffset
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	if (indirectBuffer == nil) {
		hm_print("refused: an indirect draw with no argument buffer; the command buffer is failed\n");
		hakios_metal_cb_refuse([self hakiosCb], "an indirect draw with no argument buffer");
		return;
	}
	_indirectArgs = indirectBuffer;
	_indirectOffset = indirectBufferOffset;
	[self hakiosDraw:primitive vertexStart:0 vertexCount:1 instanceCount:1 indexBuffer:nil indexType:MTLIndexTypeUInt16
	     indexOffset:0 baseVertex:0 baseInstance:0];
}

- (void)drawPatches:(NSUInteger)patches patchStart:(NSUInteger)patchStart patchCount:(NSUInteger)patchCount patchIndexBuffer:(id)patchIndexBuffer
     patchIndexBufferOffset:(NSUInteger)patchIndexBufferOffset instanceCount:(NSUInteger)instances baseInstance:(NSUInteger)baseInstance
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	(void)patches; (void)patchStart; (void)patchCount; (void)patchIndexBuffer; (void)patchIndexBufferOffset; (void)instances; (void)baseInstance;
	[self hakiosRefuseDraw:_cmd what:"has no tessellation stages (HS and DS are off); the command buffer is failed"];
}

- (void)drawPatches:(NSUInteger)patches patchIndexBuffer:(id)patchIndexBuffer patchIndexBufferOffset:(NSUInteger)patchIndexBufferOffset
     indirectBuffer:(id)indirectBuffer indirectBufferOffset:(NSUInteger)indirectBufferOffset
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	(void)patches; (void)patchIndexBuffer; (void)patchIndexBufferOffset; (void)indirectBuffer; (void)indirectBufferOffset;
	[self hakiosRefuseDraw:_cmd what:"has no tessellation stages (HS and DS are off); the command buffer is failed"];
}

- (void)drawIndexedPatches:(NSUInteger)patches patchStart:(NSUInteger)patchStart patchCount:(NSUInteger)patchCount patchIndexBuffer:(id)patchIndexBuffer
    patchIndexBufferOffset:(NSUInteger)patchIndexBufferOffset controlPointIndexBuffer:(id)controlPointIndexBuffer
 controlPointIndexBufferOffset:(NSUInteger)controlPointIndexBufferOffset instanceCount:(NSUInteger)instances baseInstance:(NSUInteger)baseInstance
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	(void)patches; (void)patchStart; (void)patchCount; (void)patchIndexBuffer; (void)patchIndexBufferOffset; (void)controlPointIndexBuffer;
	(void)controlPointIndexBufferOffset; (void)instances; (void)baseInstance;
	[self hakiosRefuseDraw:_cmd what:"has no tessellation stages (HS and DS are off); the command buffer is failed"];
}

- (void)drawIndexedPatches:(NSUInteger)patches patchIndexBuffer:(id)patchIndexBuffer patchIndexBufferOffset:(NSUInteger)patchIndexBufferOffset
   controlPointIndexBuffer:(id)controlPointIndexBuffer controlPointIndexBufferOffset:(NSUInteger)controlPointIndexBufferOffset
	    indirectBuffer:(id)indirectBuffer indirectBufferOffset:(NSUInteger)indirectBufferOffset
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	(void)patches; (void)patchIndexBuffer; (void)patchIndexBufferOffset; (void)controlPointIndexBuffer; (void)controlPointIndexBufferOffset;
	(void)indirectBuffer; (void)indirectBufferOffset;
	[self hakiosRefuseDraw:_cmd what:"has no tessellation stages (HS and DS are off); the command buffer is failed"];
}

/* the mesh draws are REAL in _MTLCommandEncoder (they re-send themselves), so they are overridden rather than left to
 * reach code written for Apple's mesh encoder */
- (void)drawMeshThreadgroups:(MTLSize)groups threadsPerObjectThreadgroup:(MTLSize)objectThreads threadsPerMeshThreadgroup:(MTLSize)meshThreads
{
	(void)groups; (void)objectThreads; (void)meshThreads;
	[self hakiosRefuseDraw:_cmd what:"has no mesh or object stages; the command buffer is failed"];
}

- (void)drawMeshThreads:(MTLSize)threads threadsPerObjectThreadgroup:(MTLSize)objectThreads threadsPerMeshThreadgroup:(MTLSize)meshThreads
{
	(void)threads; (void)objectThreads; (void)meshThreads;
	[self hakiosRefuseDraw:_cmd what:"has no mesh or object stages; the command buffer is failed"];
}

- (void)drawMeshThreadgroupsWithIndirectBuffer:(id)indirectBuffer indirectBufferOffset:(NSUInteger)indirectBufferOffset
		   threadsPerObjectThreadgroup:(MTLSize)objectThreads threadsPerMeshThreadgroup:(MTLSize)meshThreads
{
	(void)indirectBuffer; (void)indirectBufferOffset; (void)objectThreads; (void)meshThreads;
	[self hakiosRefuseDraw:_cmd what:"has no mesh or object stages; the command buffer is failed"];
}

- (void)executeCommandsInBuffer:(id)icb withRange:(NSRange)range
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	(void)icb; (void)range;
	[self hakiosRefuseDraw:_cmd what:"has no indirect command buffers (the GPU reads no draw arguments here); the command buffer is failed"];
}

- (void)executeCommandsInBuffer:(id)icb indirectBuffer:(id)indirectBuffer indirectBufferOffset:(NSUInteger)indirectBufferOffset
{
	HMT(HMT_DRAW, _commandBuffer);   /* (redfin hm-trace) */
	(void)icb; (void)indirectBuffer; (void)indirectBufferOffset;
	[self hakiosRefuseDraw:_cmd what:"has no indirect command buffers (the GPU reads no draw arguments here); the command buffer is failed"];
}

/*
 * (GPU-44) A fence orders one encoder after another: the core does that itself, whatever a pass left in the caches (the
 * attachments, a texture or buffer a stage wrote: CommandBuffer::settleWrites). A memory barrier orders draws inside this
 * encoder, which nothing else does: the core is told, and the next draw that reads what the ones before wrote waits.
 * Every allocation is resident for its whole life, so a residency request asks for nothing.
 */
- (void)updateFence:(id)fence afterStages:(MTLRenderStages)stages  { (void)fence; (void)stages; }
- (void)waitForFence:(id)fence beforeStages:(MTLRenderStages)stages { (void)fence; (void)stages; }
- (void)memoryBarrierWithScope:(MTLBarrierScope)scope afterStages:(MTLRenderStages)after beforeStages:(MTLRenderStages)before
{
	(void)scope; (void)after; (void)before;
	hakios_metal_cb_memory_barrier([self hakiosCb]);
}
- (void)memoryBarrierWithResources:(const id *)resources count:(NSUInteger)count afterStages:(MTLRenderStages)after beforeStages:(MTLRenderStages)before
{
	(void)resources; (void)count; (void)after; (void)before;
	hakios_metal_cb_memory_barrier([self hakiosCb]);
}
- (void)useResource:(id)resource usage:(MTLResourceUsage)usage { (void)resource; (void)usage; }
- (void)useResource:(id)resource usage:(MTLResourceUsage)usage stages:(MTLRenderStages)stages { (void)resource; (void)usage; (void)stages; }
- (void)useResources:(const id *)resources count:(NSUInteger)count usage:(MTLResourceUsage)usage { (void)resources; (void)count; (void)usage; }
- (void)useResources:(const id *)resources count:(NSUInteger)count usage:(MTLResourceUsage)usage stages:(MTLRenderStages)stages
{
	(void)resources; (void)count; (void)usage; (void)stages;
}
- (void)useHeap:(id)heap { (void)heap; }
- (void)useHeap:(id)heap stages:(MTLRenderStages)stages { (void)heap; (void)stages; }
- (void)useHeaps:(const id *)heaps count:(NSUInteger)count { (void)heaps; (void)count; }
- (void)useHeaps:(const id *)heaps count:(NSUInteger)count stages:(MTLRenderStages)stages { (void)heaps; (void)count; (void)stages; }

/* abstract in _MTLCommandEncoder (inheriting it aborts); a packing hint the compiler decides for itself here */
- (void)setThreadgroupPackingDisabled:(BOOL)disabled { (void)disabled; }

/* The tile an Apple GPU's imageblock covers, which the protocol lets a client read at any time. This GPU draws straight
 * into memory and has no tile here; the honest number is 0, and a READER is not a binding -- left to the catch-all it
 * would fail the next draw, which only a dropped input deserves -- so both are answered here, with a line once. */
- (NSUInteger)tileWidth
{
	HM_ONCE("a render encoder's tile width or height was asked for; this GPU draws in sysmem with no tile memory, and 0 is answered\n");
	return 0;
}

- (NSUInteger)tileHeight
{
	HM_ONCE("a render encoder's tile width or height was asked for; this GPU draws in sysmem with no tile memory, and 0 is answered\n");
	return 0;
}

/* tile shading (setTileBytes:, dispatchThreadsPerTile:, setThreadgroupMemoryLength:offset:atIndex:), function tables,
 * tessellation factor buffers, counter sampling and the object/mesh setters are declared by <MTLRenderCommandEncoder>
 * and refused through -forwardInvocation: (or Metal's own abstract bodies) above, by name */

- (void)endEncoding
{
	HMT(HMT_PASS, _commandBuffer);   /* (redfin hm-trace) */
	/* a Clear no draw spent: the pass still owes it (a pass that only clears is how many clients wipe a drawable) */
	/* (not on a command buffer a refused draw already failed -- it holds an error before commit: its first sentence is the one that matters) */
	if (hm_owes_clear(&_pass) && (hakios_metal_cb_pending([self hakiosCb]) > 0 || hakios_metal_cb_error([self hakiosCb])[0] == '\0') &&   /* (ws-hm-defer) */
	    hakios_metal_cb_clear([self hakiosCb], &_pass) != 0) {
		hm_print("refused: a pass that only clears: %s\n", hakios_metal_error());
		hakios_metal_cb_refuse([self hakiosCb], hakios_metal_error());
	}
	hm_spend_clears(&_pass);
	hakios_metal_cb_encoder_end([self hakiosCb]);   /* (redfin memless) the draws above are this encoder's last */
	if (_hmStandinKey != 0) {
		[(HakiosMetalCommandQueue *)[_commandBuffer commandQueue] hakiosPassOf:_hmStandinKey hadDraws:_hmDraws];
	}
	/* the resolves, after the pass: each multisample attachment's samples into its resolveTexture, pixel for pixel (the
	 * blit closes the pass first, so it reads what the draws wrote) */
	for (unsigned i = 0; i < 8; i++) {
		if (!_resolving[i] || (hakios_metal_cb_pending([self hakiosCb]) == 0 && hakios_metal_cb_error([self hakiosCb])[0] != '\0')) {   /* (ws-hm-defer) */
			continue;
		}
		hm_resolve([self hakiosCb], _resolveFrom[i], _resolveTo[i], _resolveLevel[i], _resolveSlice[i], "colour", i);
	}
	if (_depthResolving && _depthResolveTo != nil &&
	    (hakios_metal_cb_pending([self hakiosCb]) > 0 || hakios_metal_cb_error([self hakiosCb])[0] == '\0')) {
		hm_resolve([self hakiosCb], _depthResolveFrom, _depthResolveTo, _depthResolveLevel, _depthResolveSlice, "depth", 0);
	}
	if (_stencilResolving && _stencilResolveTo != nil &&
	    (hakios_metal_cb_pending([self hakiosCb]) > 0 || hakios_metal_cb_error([self hakiosCb])[0] == '\0')) {
		hm_resolve_stencil([self hakiosCb], _stencilResolveFrom, _stencilResolveTo);
	}
	/* the bindings were handed to hakios-metal at each draw, which holds them until the GPU is done */
	[_scratch release];
	_scratch = nil;
	if (__builtin_expect(hakios_metal_framecap_active(), 0)) {
		hakios_metal_framecap_cb_event([self hakiosCb], 11, 0, 0, 0, 0, NULL, NULL, NULL, NULL, 0);
	}
	hm_perf_end([self hakiosCb], self);   /* (ws-hm-perf) HM_PERF */
	[super endEncoding];   /* MUST: the base class retains the command buffer and this is what releases it */
}

@end

@implementation HakiosMetalParallelRenderCommandEncoder

+ (void)load
{
	hm_adopt(self, @protocol(MTLParallelRenderCommandEncoder), "MTLParallelRenderCommandEncoder");
}

HM_REFUSES_OUT_LOUD

- (instancetype)initWithHakiosCommandBuffer:(HakiosMetalCommandBuffer *)commandBuffer pass:(const struct hakios_metal_render_pass *)pass
			       colorTexture:(HakiosMetalTexture *)texture descriptor:(MTLRenderPassDescriptor *)descriptor
{
	self = [super initWithCommandBuffer:commandBuffer];   /* retains the buffer; -endEncoding gives it back */
	if (self == nil) {
		return nil;
	}
	_commandBuffer = commandBuffer;
	_pass = *pass;
	_colorTexture = [texture retain];
	_descriptor = [descriptor copy];
	_subs = [[NSMutableArray alloc] init];
	_lock = [[NSLock alloc] init];
	return self;
}

- (void)dealloc
{
	for (NSValue *v in _subs) hakios_metal_cb_free((hakios_metal_cb *)[v pointerValue]);
	[_subs release];
	[_lock release];
	[_descriptor release];
	[_colorTexture release];
	[super dealloc];
}

- (id)device { return [_commandBuffer device]; }

/* a sub-encoder: the pass as the descriptor gave it for the first, loading what came before for the rest; storing
 * always, since the next one (or the resolve) reads it */
- (id)renderCommandEncoder
{
	struct hakios_metal_render_pass pass = _pass;
	hakios_metal_cb *sub = hakios_metal_cb_new([(HakiosMetalCommandQueue *)[_commandBuffer commandQueue] hakiosQueue]);
	if (sub != NULL) {
		hakios_metal_cb_skip_refused(sub, !hm_strict());
	}

	[_lock lock];
	const BOOL first = [_subs count] == 0;
	[_subs addObject:[NSValue valueWithPointer:sub]];
	[_lock unlock];
	if (!first) {
		pass.load_action = MTLLoadActionLoad;
		pass.depth_load_action = MTLLoadActionLoad;
		pass.stencil_load_action = MTLLoadActionLoad;
		for (unsigned i = 0; i < 7; i++) pass.more[i].load_action = MTLLoadActionLoad;
	}
	pass.store_action = MTLStoreActionStore;
	pass.depth_store_action = MTLStoreActionStore;
	pass.stencil_store_action = MTLStoreActionStore;
	for (unsigned i = 0; i < 7; i++) pass.more[i].store_action = MTLStoreActionStore;
	return [[[HakiosMetalRenderCommandEncoder alloc] initWithHakiosCommandBuffer:_commandBuffer pass:&pass colorTexture:_colorTexture
										  sub:sub] autorelease];
}

/* every sub-encoder stores (above); a resolve asked for here is read from the descriptor's store action at the end */
- (void)setColorStoreAction:(MTLStoreAction)action atIndex:(NSUInteger)index
{
	if (index < 8) [[[_descriptor colorAttachments] objectAtIndexedSubscript:index] setStoreAction:action];
}
- (void)setColorStoreActionOptions:(MTLStoreActionOptions)options atIndex:(NSUInteger)index { (void)options; (void)index; }
- (void)setDepthStoreAction:(MTLStoreAction)action { [[_descriptor depthAttachment] setStoreAction:action]; }
- (void)setDepthStoreActionOptions:(MTLStoreActionOptions)options { (void)options; }
- (void)setStencilStoreAction:(MTLStoreAction)action { (void)action; }
- (void)setStencilStoreActionOptions:(MTLStoreActionOptions)options { (void)options; }

- (void)endEncoding
{
	hakios_metal_cb *cb = [_commandBuffer hakiosCommandBuffer];

	[_lock lock];
	for (NSValue *v in _subs) {
		hakios_metal_cb *sub = (hakios_metal_cb *)[v pointerValue];

		if (hakios_metal_cb_append(cb, sub) != 0) {
			hm_print("refused: a parallel render pass's sub-encoder: %s\n", hakios_metal_error());
		}
		hakios_metal_cb_free(sub);
	}
	const BOOL none = [_subs count] == 0;
	[_subs removeAllObjects];
	[_lock unlock];
	/* no sub-encoder at all: the pass's own Clear is still owed */
	if (none && hm_owes_clear(&_pass) && hakios_metal_cb_error(cb)[0] == '\0' && hakios_metal_cb_clear(cb, &_pass) != 0) {
		hm_print("refused: a parallel pass that only clears: %s\n", hakios_metal_error());
		hakios_metal_cb_refuse(cb, hakios_metal_error());
	}
	/* the resolves, once, over everything the sub-encoders drew */
	for (NSUInteger i = 0; i < 8; i++) {
		MTLRenderPassColorAttachmentDescriptor *c = [[_descriptor colorAttachments] objectAtIndexedSubscript:i];
		const MTLStoreAction a = [c storeAction];
		HakiosMetalTexture *from = (HakiosMetalTexture *)[c texture], *to = (HakiosMetalTexture *)[c resolveTexture];

		if (from == nil || to == nil || hakios_metal_cb_error(cb)[0] != '\0' ||
		    !(a == MTLStoreActionMultisampleResolve || a == MTLStoreActionStoreAndMultisampleResolve || a == MTLStoreActionUnknown)) {
			continue;
		}
		hm_resolve(cb, from, to, (unsigned)[c resolveLevel], hm_resolve_slice(c), "colour", (unsigned)i);
	}
	{   /* (GPU-44) */
		MTLRenderPassDepthAttachmentDescriptor *da = [_descriptor depthAttachment];
		const MTLStoreAction a = [da storeAction];

		if (hm_depth_resolves(da) && hakios_metal_cb_error(cb)[0] == '\0' &&
		    (a == MTLStoreActionMultisampleResolve || a == MTLStoreActionStoreAndMultisampleResolve || a == MTLStoreActionUnknown)) {
			hm_resolve(cb, (HakiosMetalTexture *)[da texture], (HakiosMetalTexture *)[da resolveTexture], (unsigned)[da resolveLevel],
				   hm_resolve_slice(da), "depth", 0);
		}
		MTLRenderPassStencilAttachmentDescriptor *sa = [_descriptor stencilAttachment];
		const MTLStoreAction s = [sa storeAction];

		if (hm_depth_resolves(sa) && hakios_metal_cb_error(cb)[0] == '\0' &&
		    (s == MTLStoreActionMultisampleResolve || s == MTLStoreActionStoreAndMultisampleResolve || s == MTLStoreActionUnknown)) {
			hm_resolve_stencil(cb, (HakiosMetalTexture *)[sa texture], (HakiosMetalTexture *)[sa resolveTexture]);
		}
	}
	[super endEncoding];   /* MUST: the base class retains the command buffer and this is what releases it */
}

@end
