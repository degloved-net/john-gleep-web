extends SceneTree

const MIN_SIZE = 512
const BLOCK_BYTES = {Image.FORMAT_DXT1: 8, Image.FORMAT_DXT5: 16, Image.FORMAT_RGTC_RG: 16}

var project: String = OS.get_cmdline_user_args()[0]
var saved: int = 0


func _init():
	scan(project)
	print("saved %d mb of textures" % (saved / 1000000))
	quit()


func scan(path: String):
	for folder in DirAccess.get_directories_at(path):
		if not folder.begins_with(".") or folder == ".assets":
			scan(path.path_join(folder))
	for file in DirAccess.get_files_at(path):
		if file.ends_with(".import") and ".ctex" in FileAccess.get_file_as_string(path.path_join(file)):
			shrink_import(path.path_join(file))


func shrink_import(path: String):
	var config = ConfigFile.new()
	if config.load(path) != OK:
		return
	var targets: Array = config.get_value("deps", "dest_files", []).map(func(target): return target.replace("res:/", project))
	var changed = false
	for target in targets:
		if target.ends_with(".ctex") and FileAccess.file_exists(target):
			changed = shrink(target) or changed
	if not changed:
		return
	var hash = HashingContext.new()
	hash.start(HashingContext.HASH_MD5)
	for target in targets:
		hash.update(FileAccess.get_file_as_bytes(target))
	var md5_path = targets[0].get_basename().trim_suffix(".s3tc")
	var text = FileAccess.get_file_as_string(md5_path + ".md5").strip_edges().split("\n")
	text[1] = 'dest_md5="%s"' % hash.finish().hex_encode()
	FileAccess.open(md5_path + ".md5", FileAccess.WRITE).store_string("\n".join(text) + "\n\n")


func shrink(path: String) -> bool:
	var bytes = FileAccess.get_file_as_bytes(path)
	var width = bytes.decode_u16(40)
	var height = bytes.decode_u16(42)
	var mipmaps = bytes.decode_u32(44)
	var format = bytes.decode_u32(48)
	if bytes.decode_u32(36) != 0 or maxi(width, height) < MIN_SIZE or not BLOCK_BYTES.has(format):
		return false

	var data = bytes.slice(52)
	var header = bytes.slice(0, 52)
	if mipmaps > 0:
		if width % 8 or height % 8:
			return false
		data = data.slice(width * height / 16 * BLOCK_BYTES[format])
		width /= 2
		height /= 2
		mipmaps -= 1
	else:
		var image = Image.create_from_data(width, height, false, format, data)
		image.decompress()
		width = maxi(width / 8, 1) * 4
		height = maxi(height / 8, 1) * 4
		image.resize(width, height, Image.INTERPOLATE_CUBIC)
		image.compress_from_channels(Image.COMPRESS_S3TC, Image.USED_CHANNELS_RGB if format == Image.FORMAT_DXT1 else Image.USED_CHANNELS_RGBA)
		if image.get_format() != format:
			return false
		data = image.get_data()

	header.encode_u16(40, width)
	header.encode_u16(42, height)
	header.encode_u32(44, mipmaps)
	saved += bytes.size() - header.size() - data.size()
	FileAccess.open(path, FileAccess.WRITE).store_buffer(header + data)
	return true
