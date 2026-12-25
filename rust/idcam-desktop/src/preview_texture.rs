use eframe::egui::TextureId;
use eframe::glow::{self, HasContext};

/// The renderer owns the registered texture until the GL context is destroyed.
pub struct PreviewGpu {
    texture: glow::Texture,
    id: TextureId,
    size: [usize; 2],
    max_size: usize,
}

/// Upload decoded BGRA without a CPU color conversion or per-frame allocation.
/// Call on the eframe UI thread while its GL context is current.
pub fn upload(
    gpu: &mut Option<PreviewGpu>,
    frame: &mut eframe::Frame,
    size: [usize; 2],
    bgra: &[u8],
) -> Result<TextureId, &'static str> {
    let [width, height] = size;
    if width == 0
        || height == 0
        || width.checked_mul(height).and_then(|n| n.checked_mul(4)) != Some(bgra.len())
        || width > i32::MAX as usize
        || height > i32::MAX as usize
    {
        return Err("invalid BGRA dimensions");
    }
    let gl = frame.gl().cloned().ok_or("OpenGL renderer unavailable")?;
    let max_size = gpu.as_ref().map_or_else(
        || unsafe { gl.get_parameter_i32(glow::MAX_TEXTURE_SIZE) }.max(0) as usize,
        |existing| existing.max_size,
    );
    if width > max_size || height > max_size {
        return Err("preview exceeds maximum GL texture size");
    }
    let fresh = gpu.is_none();
    let texture = match gpu.as_ref() {
        Some(existing) => existing.texture,
        None => unsafe {
            gl.create_texture()
                .map_err(|_| "cannot create GL texture")?
        },
    };
    let allocate = gpu.as_ref().is_none_or(|existing| existing.size != size);
    unsafe {
        gl.active_texture(glow::TEXTURE0);
        gl.bind_texture(glow::TEXTURE_2D, Some(texture));
        gl.pixel_store_i32(glow::UNPACK_ALIGNMENT, 4);
        if fresh {
            gl.tex_parameter_i32(
                glow::TEXTURE_2D,
                glow::TEXTURE_MIN_FILTER,
                glow::LINEAR as i32,
            );
            gl.tex_parameter_i32(
                glow::TEXTURE_2D,
                glow::TEXTURE_MAG_FILTER,
                glow::LINEAR as i32,
            );
            gl.tex_parameter_i32(
                glow::TEXTURE_2D,
                glow::TEXTURE_WRAP_S,
                glow::CLAMP_TO_EDGE as i32,
            );
            gl.tex_parameter_i32(
                glow::TEXTURE_2D,
                glow::TEXTURE_WRAP_T,
                glow::CLAMP_TO_EDGE as i32,
            );
        }
        if allocate {
            gl.tex_image_2d(
                glow::TEXTURE_2D,
                0,
                glow::RGBA8 as i32,
                width as i32,
                height as i32,
                0,
                glow::BGRA,
                glow::UNSIGNED_BYTE,
                glow::PixelUnpackData::Slice(Some(bgra)),
            );
        } else {
            gl.tex_sub_image_2d(
                glow::TEXTURE_2D,
                0,
                0,
                0,
                width as i32,
                height as i32,
                glow::BGRA,
                glow::UNSIGNED_BYTE,
                glow::PixelUnpackData::Slice(Some(bgra)),
            );
        }
        let error = if allocate {
            gl.get_error()
        } else {
            glow::NO_ERROR
        };
        gl.bind_texture(glow::TEXTURE_2D, None);
        if error != glow::NO_ERROR {
            if fresh {
                gl.delete_texture(texture);
            }
            return Err("GL rejected BGRA texture upload");
        }
    }
    if let Some(existing) = gpu.as_mut() {
        existing.size = size;
        Ok(existing.id)
    } else {
        let id = frame.register_native_glow_texture(texture);
        *gpu = Some(PreviewGpu {
            texture,
            id,
            size,
            max_size,
        });
        Ok(id)
    }
}
