#pragma once
struct IDirect3DTexture9;
// Straight BGRA decoded by WIC from this DLL's RCDATA. Caller owns the managed texture.
IDirect3DTexture9 *load_art_texture(int id, int *width, int *height, bool mipmaps = false);
