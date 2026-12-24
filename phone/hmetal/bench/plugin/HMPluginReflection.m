/*
 * HMPluginReflection.m — pipeline reflection (MTLRenderPipelineReflection, MTLComputePipelineReflection)
 * derived from AIR module metadata via hakios_metal_function_reflection (air_module_reflection).
 * Adapted from hakios-xnu-kernel/graphics/arcturus/runtime/ArcturusEngineCA.m (MIT).
 */
#import "HMPluginInternal.h"

@interface HakiosReflTexture : MTLTextureReferenceType {
@public
	MTLDataType _textureDataType;
	MTLTextureType _textureType;
	MTLArgumentAccess _access;
	BOOL _depth;
}
@end

@implementation HakiosReflTexture
- (MTLDataType)dataType { return MTLDataTypeTexture; }
- (MTLDataType)textureDataType { return _textureDataType; }
- (MTLTextureType)textureType { return _textureType; }
- (MTLArgumentAccess)access { return _access; }
- (BOOL)isDepthTexture { return _depth; }
@end

@interface HakiosReflStruct : MTLStructType {
@public
	NSArray *_members;
}
@end

@implementation HakiosReflStruct
- (void)dealloc { [_members release]; [super dealloc]; }
- (MTLDataType)dataType { return MTLDataTypeStruct; }
- (NSArray *)members { return _members; }
- (MTLStructMember *)memberByName:(NSString *)name
{
	for (MTLStructMember *m in _members) {
		if ([[m name] isEqualToString:name]) return m;
	}
	return nil;
}
@end

@interface HakiosReflPointer : MTLPointerType {
@public
	MTLDataType _elementType;
	MTLArgumentAccess _access;
	NSUInteger _alignment, _dataSize;
	BOOL _argumentBuffer;
	MTLStructType *_struct;
}
@end

@implementation HakiosReflPointer
- (void)dealloc { [_struct release]; [super dealloc]; }
- (MTLDataType)dataType { return MTLDataTypePointer; }
- (MTLDataType)elementType { return _elementType; }
- (MTLArgumentAccess)access { return _access; }
- (NSUInteger)alignment { return _alignment; }
- (NSUInteger)dataSize { return _dataSize; }
- (BOOL)elementIsArgumentBuffer { return _argumentBuffer; }
- (MTLStructType *)elementStructType { return _struct; }
- (MTLArrayType *)elementArrayType { return nil; }
@end

@interface HakiosReflArray : MTLArrayType {
@public
	MTLDataType _elementType;
	NSUInteger _length, _stride, _indexStride;
	MTLStructType *_struct;
	MTLTextureReferenceType *_texture;
	MTLPointerType *_pointer;
}
@end

@implementation HakiosReflArray
- (void)dealloc { [_struct release]; [_texture release]; [_pointer release]; [super dealloc]; }
- (MTLDataType)dataType { return MTLDataTypeArray; }
- (MTLDataType)elementType { return _elementType; }
- (NSUInteger)arrayLength { return _length; }
- (NSUInteger)stride { return _stride; }
- (NSUInteger)argumentIndexStride { return _indexStride; }
- (MTLStructType *)elementStructType { return _struct; }
- (MTLArrayType *)elementArrayType { return nil; }
- (MTLTextureReferenceType *)elementTextureReferenceType { return _texture; }
- (MTLPointerType *)elementPointerType { return _pointer; }
@end

@interface HakiosReflMember : MTLStructMember {
@public
	NSString *_name;
	NSUInteger _offset, _argumentIndex, _size;
	MTLDataType _dataType;
	MTLStructType *_struct;
	MTLArrayType *_array;
	MTLTextureReferenceType *_texture;
	MTLPointerType *_pointer;
}
@end

@implementation HakiosReflMember
- (void)dealloc { [_name release]; [_struct release]; [_array release]; [_texture release]; [_pointer release]; [super dealloc]; }
- (NSString *)name { return _name; }
- (NSUInteger)offset { return _offset; }
- (MTLDataType)dataType { return _dataType; }
- (MTLStructType *)structType { return _struct; }
- (MTLArrayType *)arrayType { return _array; }
- (MTLTextureReferenceType *)textureReferenceType { return _texture; }
- (MTLPointerType *)pointerType { return _pointer; }
- (NSUInteger)argumentIndex { return _argumentIndex; }
- (NSString *)description
{
	return [NSString stringWithFormat:@"<%@ %@ at %lu, type %lu, id %lu>", [self class], _name, (unsigned long)_offset,
					  (unsigned long)_dataType, (unsigned long)_argumentIndex];
}
@end

@interface HakiosReflBinding : NSObject <MTLBinding> {
@public
	NSString *_name;
	MTLBindingType _type;
	MTLArgumentAccess _access;
	NSUInteger _index;
	BOOL _used;
}
@end

@implementation HakiosReflBinding
- (void)dealloc { [_name release]; [super dealloc]; }
- (NSString *)name { return _name; }
- (MTLBindingType)type { return _type; }
- (MTLArgumentAccess)access { return _access; }
- (NSUInteger)index { return _index; }
- (BOOL)isUsed { return _used; }
- (BOOL)isArgument { return NO; }
/* (GPU-44) a binding answers MTLArgument's questions too, as Apple's MTLBindingInternal does: the reflection's older
 * -vertexArguments, -fragmentArguments and -arguments hand out the same objects as its bindings (SceneKit builds every
 * binding of its materials from those alone). A question of another kind of argument is answered with nothing. */
- (BOOL)isActive { return _used; }
- (NSUInteger)arrayLength { return 1; }
- (NSUInteger)bufferAlignment { return 0; }
- (NSUInteger)bufferDataSize { return 0; }
- (MTLDataType)bufferDataType { return MTLDataTypeNone; }
- (MTLStructType *)bufferStructType { return nil; }
- (MTLPointerType *)bufferPointerType { return nil; }
- (NSUInteger)threadgroupMemoryAlignment { return 0; }
- (NSUInteger)threadgroupMemoryDataSize { return 0; }
- (MTLTextureType)textureType { return MTLTextureType1D; }
- (MTLDataType)textureDataType { return MTLDataTypeNone; }
- (BOOL)isDepthTexture { return NO; }
- (NSString *)description
{
	return [NSString stringWithFormat:@"<%@ %@ type %ld at %lu%s>", [self class], _name, (long)_type, (unsigned long)_index,
					  _used ? "" : ", unused"];
}
@end

@interface HakiosReflBufferBinding : HakiosReflBinding <MTLBufferBinding> {
@public
	NSUInteger _alignment, _dataSize;
	MTLDataType _dataType;
	MTLStructType *_struct;
	MTLPointerType *_pointer;
	BOOL _isSet;
	NSUInteger _setCount;
	NSUInteger *_ids, *_offsets, *_strides, *_lengths;
	BOOL *_data;
}
- (void)hakiosLayOut:(NSArray *)members;
- (id)hakiosEncoderWithDevice:(id)device;
@end

@implementation HakiosReflBufferBinding
- (void)dealloc
{
	free(_ids);
	free(_offsets);
	free(_strides);
	free(_lengths);
	free(_data);
	[_struct release];
	[_pointer release];
	[super dealloc];
}
- (NSUInteger)bufferAlignment { return _alignment; }
- (NSUInteger)bufferDataSize { return _dataSize; }
- (MTLDataType)bufferDataType { return _dataType; }
- (MTLStructType *)bufferStructType { return _struct; }
- (MTLPointerType *)bufferPointerType { return _pointer; }

static BOOL
hm_refl_descriptor(MTLDataType type)
{
	return type == MTLDataTypeTexture || type == MTLDataTypeSampler || type == MTLDataTypePointer;
}

/* the set's members as an encoder lays them out: a member a row; a struct member that holds descriptors -- VFX's
 * texture2d_wrapper -- its members, each a row at the struct's offset plus its own (their ids are already absolute),
 * as the front end flattens it (argbuf_members) */
- (void)hakiosLayOut:(NSArray *)members
{
	NSUInteger cap = 0;

	for (HakiosReflMember *m in members) {
		cap += 1 + (m->_struct != nil ? [[m->_struct members] count] : 0);
	}
	_isSet = YES;
	_ids = calloc(cap + 1, sizeof(NSUInteger));
	_offsets = calloc(cap + 1, sizeof(NSUInteger));
	_strides = calloc(cap + 1, sizeof(NSUInteger));
	_lengths = calloc(cap + 1, sizeof(NSUInteger));
	_data = calloc(cap + 1, sizeof(BOOL));
	_setCount = 0;
	for (HakiosReflMember *m in members) {
		const MTLDataType element = m->_array != nil ? [m->_array elementType] : m->_dataType;
		const NSUInteger length = m->_array != nil ? [m->_array arrayLength] : 1;
		BOOL inner = NO;

		if (m->_struct != nil) {
			for (HakiosReflMember *i in [m->_struct members]) inner |= hm_refl_descriptor(i->_dataType);
		}
		if (inner) {
			for (HakiosReflMember *i in [m->_struct members]) {
				const BOOL descriptor = hm_refl_descriptor(i->_dataType);

				_ids[_setCount] = i->_argumentIndex;
				_offsets[_setCount] = m->_offset + i->_offset;
				_strides[_setCount] = descriptor ? 8 : i->_size;
				_lengths[_setCount] = 1;
				_data[_setCount] = !descriptor;
				_setCount++;
			}
			continue;
		}
		_ids[_setCount] = m->_argumentIndex;
		_offsets[_setCount] = m->_offset;
		_strides[_setCount] = hm_refl_descriptor(element) ? 8 : m->_size;
		_lengths[_setCount] = length;
		_data[_setCount] = !hm_refl_descriptor(element);
		_setCount++;
	}
}

- (id)hakiosEncoderWithDevice:(id)device
{
	return [[HakiosMetalArgumentEncoder alloc] initWithDevice:device ids:_ids offsets:_offsets strides:_strides lengths:_lengths
							       data:_data count:_setCount length:_dataSize alignment:_alignment];
}
@end

@interface HakiosReflTextureBinding : HakiosReflBinding <MTLTextureBinding> {
@public
	MTLTextureType _textureType;
	MTLDataType _textureDataType;
	BOOL _depth;
	NSUInteger _arrayLength;
}
@end

@implementation HakiosReflTextureBinding
- (MTLTextureType)textureType { return _textureType; }
- (MTLDataType)textureDataType { return _textureDataType; }
- (BOOL)isDepthTexture { return _depth; }
- (NSUInteger)arrayLength { return _arrayLength; }
@end

@interface HakiosReflThreadgroupBinding : HakiosReflBinding <MTLThreadgroupBinding> {
@public
	NSUInteger _alignment, _dataSize;
}
@end

@implementation HakiosReflThreadgroupBinding
- (NSUInteger)threadgroupMemoryAlignment { return _alignment; }
- (NSUInteger)threadgroupMemoryDataSize { return _dataSize; }
@end

@interface HakiosReflRender : MTLRenderPipelineReflection {
@public
	NSArray *_vertex, *_fragment;
}
@end

@implementation HakiosReflRender
- (void)dealloc { [_vertex release]; [_fragment release]; [super dealloc]; }
- (NSArray *)vertexBindings { return _vertex; }
- (NSArray *)fragmentBindings { return _fragment; }
- (NSArray *)tileBindings { return @[]; }
- (NSArray *)objectBindings { return @[]; }
- (NSArray *)meshBindings { return @[]; }
- (NSArray *)vertexArguments { return _vertex; }       /* (GPU-44) */
- (NSArray *)fragmentArguments { return _fragment; }
- (NSArray *)tileArguments { return @[]; }
@end

@interface HakiosReflCompute : MTLComputePipelineReflection {
@public
	NSArray *_bindings;
}
@end

@implementation HakiosReflCompute
- (void)dealloc { [_bindings release]; [super dealloc]; }
- (NSArray *)bindings { return _bindings; }
- (NSArray *)arguments { return _bindings; }   /* (GPU-44) */
@end

static MTLDataType
hm_refl_number(const char *name)
{
	static const struct { const char *name; MTLDataType type; } scalars[] = {
		{ "float", MTLDataTypeFloat }, { "half", MTLDataTypeHalf }, { "int", MTLDataTypeInt }, { "uint", MTLDataTypeUInt },
		{ "short", MTLDataTypeShort }, { "ushort", MTLDataTypeUShort }, { "char", MTLDataTypeChar }, { "uchar", MTLDataTypeUChar },
		{ "bool", MTLDataTypeBool }, { "long", MTLDataTypeLong }, { "ulong", MTLDataTypeULong },
	};
	size_t alpha = 0;

	if (name == NULL) return MTLDataTypeNone;
	if (strncmp(name, "packed_", 7) == 0) name += 7;
	if (strncmp(name, "metal::", 7) == 0) name += 7;
	while ((name[alpha] >= 'a' && name[alpha] <= 'z') || name[alpha] == '_') alpha++;
	for (size_t i = 0; i < sizeof(scalars) / sizeof(scalars[0]); i++) {
		const char *rest = name + alpha;

		if (strlen(scalars[i].name) != alpha || strncmp(scalars[i].name, name, alpha) != 0) continue;
		if (rest[0] == 0) return scalars[i].type;
		if (rest[0] >= '2' && rest[0] <= '4' && rest[1] == 0) return scalars[i].type + (MTLDataType)(rest[0] - '1');
		if (rest[0] >= '2' && rest[0] <= '4' && rest[1] == 'x' && rest[2] >= '2' && rest[2] <= '4' && rest[3] == 0) {
			const unsigned k = (unsigned)(rest[0] - '2') * 3 + (unsigned)(rest[2] - '2');

			if (scalars[i].type == MTLDataTypeFloat) return MTLDataTypeFloat2x2 + k;
			if (scalars[i].type == MTLDataTypeHalf) return MTLDataTypeHalf2x2 + k;
		}
		return MTLDataTypeNone;
	}
	return MTLDataTypeNone;
}

static HakiosReflTexture *
hm_refl_texture(const char *name)
{
	static const struct { const char *name; MTLTextureType type; BOOL depth; } kinds[] = {
		{ "texture1d", MTLTextureType1D, NO }, { "texture1d_array", MTLTextureType1DArray, NO },
		{ "texture2d", MTLTextureType2D, NO }, { "texture2d_array", MTLTextureType2DArray, NO },
		{ "texture2d_ms", MTLTextureType2DMultisample, NO }, { "texture2d_ms_array", MTLTextureType2DMultisampleArray, NO },
		{ "texture3d", MTLTextureType3D, NO }, { "texturecube", MTLTextureTypeCube, NO },
		{ "texturecube_array", MTLTextureTypeCubeArray, NO }, { "texture_buffer", MTLTextureTypeTextureBuffer, NO },
		{ "depth2d", MTLTextureType2D, YES }, { "depth2d_array", MTLTextureType2DArray, YES },
		{ "depth2d_ms", MTLTextureType2DMultisample, YES }, { "depth2d_ms_array", MTLTextureType2DMultisampleArray, YES },
		{ "depthcube", MTLTextureTypeCube, YES }, { "depthcube_array", MTLTextureTypeCubeArray, YES },
	};
	HakiosReflTexture *t = [[[HakiosReflTexture alloc] init] autorelease];
	const char *lt = name != NULL ? strchr(name, '<') : NULL;
	const size_t head = lt != NULL ? (size_t)(lt - name) : (name != NULL ? strlen(name) : 0);

	t->_textureType = MTLTextureType2D;
	t->_textureDataType = MTLDataTypeFloat;
	t->_access = MTLArgumentAccessReadOnly;
	if (name == NULL) return t;
	if (strncmp(name, "metal::", 7) == 0) name += 7;
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		if (strlen(kinds[i].name) == head && strncmp(kinds[i].name, name, head) == 0) {
			t->_textureType = kinds[i].type;
			t->_depth = kinds[i].depth;
		}
	}
	if (lt != NULL) {
		char element[32] = "";
		const char *comma = strchr(lt, ',');
		size_t n = comma != NULL ? (size_t)(comma - lt - 1) : strcspn(lt + 1, ">");
		MTLDataType dt;

		snprintf(element, sizeof(element), "%.*s", (int)MIN(n, sizeof(element) - 1), lt + 1);
		if ((dt = hm_refl_number(element)) != MTLDataTypeNone) t->_textureDataType = dt;
		if (comma != NULL) {
			while (*++comma == ' ') {}
			t->_access = strncmp(comma, "read_write", 10) == 0 ? MTLArgumentAccessReadWrite :
				     strncmp(comma, "write", 5) == 0 ? MTLArgumentAccessWriteOnly : MTLArgumentAccessReadOnly;
		}
	}
	return t;
}

static HakiosReflStruct *
hm_refl_struct(NSArray *members)
{
	HakiosReflStruct *st = [[[HakiosReflStruct alloc] init] autorelease];

	st->_members = [members copy];
	return st;
}

static NSUInteger
hm_refl_uint(NSArray *f, NSUInteger i)
{
	return i < [f count] ? (NSUInteger)strtoull([f[i] UTF8String], NULL, 10) : 0;
}

static NSArray *
hm_refl_members(NSArray *lines, NSUInteger *at, NSUInteger depth)
{
	NSMutableArray *members = [NSMutableArray array];

	while (*at < [lines count]) {
		NSArray *f = lines[*at];
		NSUInteger d;

		if ([f count] < 12 || ![f[0] isEqualToString:@"M"]) break;
		if ((d = hm_refl_uint(f, 1)) < depth) break;
		(*at)++;
		if (d > depth) continue;
		{
			const NSUInteger offset = hm_refl_uint(f, 2), size = hm_refl_uint(f, 3), count = hm_refl_uint(f, 4);
			const long long ident = strtoll([f[5] UTF8String], NULL, 10);
			const char kind = [f[6] length] ? [f[6] characterAtIndex:0] : 'o', *type = [f[8] UTF8String];
			NSArray *inner = kind == 'x' || kind == 'b' ? hm_refl_members(lines, at, depth + 1) : nil;
			HakiosReflMember *m = [[HakiosReflMember alloc] init];
			MTLDataType element;
			id st = nil, tex = nil, ptr = nil;

			m->_name = [f[7] copy];
			m->_offset = offset;
			m->_size = size;
			m->_argumentIndex = ident >= 0 ? (NSUInteger)ident : 0;
			switch (kind) {
			case 'x':
				element = MTLDataTypeStruct;
				st = hm_refl_struct(inner);
				break;
			case 't':
				element = MTLDataTypeTexture;
				tex = hm_refl_texture(type);
				break;
			case 's':
				element = MTLDataTypeSampler;
				break;
			case 'b': {
				HakiosReflPointer *p = [[[HakiosReflPointer alloc] init] autorelease];

				element = MTLDataTypePointer;
				p->_struct = [inner count] ? [hm_refl_struct(inner) retain] : nil;
				p->_elementType = p->_struct != nil ? MTLDataTypeStruct : hm_refl_number(type);
				p->_access = MTLArgumentAccessReadOnly;
				p->_dataSize = hm_refl_uint(f, 9);
				p->_alignment = hm_refl_uint(f, 10);
				p->_argumentBuffer = hm_refl_uint(f, 11) != 0;
				ptr = p;
				break;
			}
			default:
				element = hm_refl_number(type);
				break;
			}
			if (count > 0) {
				HakiosReflArray *a = [[HakiosReflArray alloc] init];

				a->_elementType = element;
				a->_length = count;
				a->_stride = size;
				a->_indexStride = 1;
				a->_struct = [st retain];
				a->_texture = [tex retain];
				a->_pointer = [ptr retain];
				m->_dataType = MTLDataTypeArray;
				m->_array = a;
				m->_struct = [st retain];
			} else {
				m->_dataType = element;
				m->_struct = [st retain];
				m->_texture = [tex retain];
				m->_pointer = [ptr retain];
			}
			[members addObject:m];
			[m release];
		}
	}
	return members;
}

static NSArray *
hm_refl_bindings(NSData *air, NSString *function)
{
	NSMutableArray *lines = [NSMutableArray array], *bindings = [NSMutableArray array];
	NSUInteger at = 0;
	char *text;
	int n;

	if (air == nil || [air length] == 0) return nil;
	if ((n = hakios_metal_function_reflection([air bytes], [air length], NULL, 0)) < 0) {
		hm_print("refused: the reflection of %s: %s; it is nil\n", [function UTF8String], hakios_metal_error());
		return nil;
	}
	text = malloc((size_t)n + 1);
	if (text == NULL) return nil;
	hakios_metal_function_reflection([air bytes], [air length], text, (size_t)n + 1);
	for (NSString *l in [[NSString stringWithUTF8String:text] componentsSeparatedByString:@"\n"]) {
		if ([l length] != 0) [lines addObject:[l componentsSeparatedByString:@"\t"]];
	}
	free(text);
	while (at < [lines count]) {
		NSArray *f = lines[at++];
		const unichar tag = [f[0] length] ? [f[0] characterAtIndex:0] : 0;

		if ((tag == 'A' || tag == 'B') && [f count] >= 10) {
			NSArray *members = hm_refl_members(lines, &at, 0);
			HakiosReflBufferBinding *b = [[HakiosReflBufferBinding alloc] init];
			HakiosReflPointer *p = [[HakiosReflPointer alloc] init];

			b->_name = [f[8] copy];
			b->_type = MTLBindingTypeBuffer;
			b->_index = hm_refl_uint(f, 1);
			b->_access = (MTLArgumentAccess)hm_refl_uint(f, 3);
			b->_used = hm_refl_uint(f, 4) != 0;
			b->_dataSize = hm_refl_uint(f, 5);
			b->_alignment = hm_refl_uint(f, 6);
			b->_struct = [members count] ? [hm_refl_struct(members) retain] : nil;
			b->_dataType = b->_struct != nil ? MTLDataTypeStruct : hm_refl_number([f[9] UTF8String]);
			p->_elementType = b->_dataType;
			p->_access = b->_access;
			p->_alignment = b->_alignment;
			p->_dataSize = b->_dataSize;
			p->_argumentBuffer = tag == 'A';
			p->_struct = [b->_struct retain];
			b->_pointer = p;
			if (tag == 'A') [b hakiosLayOut:members];
			[bindings addObject:b];
			[b release];
		} else if (tag == 'T' && [f count] >= 7) {
			HakiosReflTextureBinding *t = [[HakiosReflTextureBinding alloc] init];
			HakiosReflTexture *tt = hm_refl_texture([f[6] UTF8String]);

			t->_name = [f[5] copy];
			t->_type = MTLBindingTypeTexture;
			t->_index = hm_refl_uint(f, 1);
			t->_arrayLength = MAX(hm_refl_uint(f, 2), (NSUInteger)1);
			t->_access = (MTLArgumentAccess)hm_refl_uint(f, 3);
			t->_used = hm_refl_uint(f, 4) != 0;
			t->_textureType = tt->_textureType;
			t->_textureDataType = tt->_textureDataType;
			t->_depth = tt->_depth;
			[bindings addObject:t];
			[t release];
		} else if (tag == 'S' && [f count] >= 5) {
			HakiosReflBinding *b = [[HakiosReflBinding alloc] init];

			b->_name = [f[4] copy];
			b->_type = MTLBindingTypeSampler;
			b->_index = hm_refl_uint(f, 1);
			b->_used = hm_refl_uint(f, 3) != 0;
			[bindings addObject:b];
			[b release];
		} else if (tag == 'G' && [f count] >= 5) {
			HakiosReflThreadgroupBinding *g = [[HakiosReflThreadgroupBinding alloc] init];

			g->_name = [f[4] copy];
			g->_type = MTLBindingTypeThreadgroupMemory;
			g->_index = hm_refl_uint(f, 1);
			g->_dataSize = hm_refl_uint(f, 2);
			g->_alignment = hm_refl_uint(f, 3);
			g->_used = YES;
			[bindings addObject:g];
			[g release];
		}
	}
	return bindings;
}

static NSArray *
hm_refl_function(id function)
{
	static char key;
	SEL bitcode = sel_getUid("bitcodeData");
	NSArray *kept;

	if (function == nil) return @[];
	if ((kept = objc_getAssociatedObject(function, &key)) != nil) return kept;
	if (![function respondsToSelector:bitcode]) return nil;
	kept = hm_refl_bindings(((NSData *(*)(id, SEL))objc_msgSend)(function, bitcode), [function name]);
	if (kept != nil) objc_setAssociatedObject(function, &key, kept, OBJC_ASSOCIATION_RETAIN);
	return kept;
}

MTLRenderPipelineReflection *
hm_refl_render(MTLRenderPipelineDescriptor *descriptor)
{
	NSArray *vertex = hm_refl_function([descriptor vertexFunction]), *fragment = hm_refl_function([descriptor fragmentFunction]);
	HakiosReflRender *r;

	if (vertex == nil || fragment == nil) return nil;
	r = [[[HakiosReflRender alloc] init] autorelease];
	r->_vertex = [vertex retain];
	r->_fragment = [fragment retain];
	return r;
}

MTLComputePipelineReflection *
hm_refl_compute(id function)
{
	NSArray *bindings = hm_refl_function(function);
	HakiosReflCompute *r;

	if (bindings == nil) return nil;
	r = [[[HakiosReflCompute alloc] init] autorelease];
	r->_bindings = [bindings retain];
	return r;
}

/* a set as a pipeline's reflection lays it out (hm_refl_bindings): VFX encodes its materials' sets so */
id
hm_refl_buffer_encoder(id binding, id device)
{
	if (![binding isKindOfClass:[HakiosReflBufferBinding class]] || !((HakiosReflBufferBinding *)binding)->_isSet) {
		hm_print("refused: -newArgumentEncoderWithBufferBinding: %s, which is not an argument buffer of this device's reflection; "
			 "it returns nil\n", [[binding description] UTF8String]);
		return nil;
	}
	return [(HakiosReflBufferBinding *)binding hakiosEncoderWithDevice:device];
}
