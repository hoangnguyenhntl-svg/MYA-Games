/*
 * MIDPath - Copyright (C) 2006-2008 Guillaume Legris, Mathieu Legris
 * 
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License version
 * 2 only, as published by the Free Software Foundation. 
 * 
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License version 2 for more details. 
 * 
 * You should have received a copy of the GNU General Public License
 * version 2 along with this work; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA
 * 02110-1301 USA 
 */
package org.thenesis.midpath.ui.toolkit.virtual;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Hashtable;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.lcdui.UIToolkit;
import javax.microedition.lcdui.game.Sprite;

import org.thenesis.microbackend.ui.image.png.ColorModel;
import org.thenesis.microbackend.ui.image.png.ImageConsumer;
import org.thenesis.microbackend.ui.image.png.PngImage;

import com.sun.midp.log.Logging;

public class VirtualImage extends Image {

	static {
		PngImage.setProgressiveDisplay(false);
	}

	VirtualSurface surface;
	private boolean isMutable = false;

	public VirtualImage(int w, int h) {
		surface = createSurface(w, h);
		imgWidth = w;
		imgHeight = h;
		isMutable = true;
		// MYA Games: a new mutable image is white and opaque (MIDP); it was transparent black
		MyaBlit.fill(surface.data, w, 0, 0, w, h, 0xFFFFFFFF);
	}

	private void setDimensions(int w, int h) {
		this.imgWidth = w;
		this.imgHeight = h;
	}

	public VirtualImage(byte[] imageData, int imageOffset, int imageLength) throws IOException {
		this(new ByteArrayInputStream(imageData, imageOffset, imageLength));
	}

	private VirtualSurface createSurface(int w, int h) {
		return ((VirtualToolkit) UIToolkit.getToolkit()).getBackend().createSurface(w, h);
	}

	public VirtualImage(InputStream is) throws IOException {

		// MYA Games: MIDP says a missing or broken image is an IOException. MIDPath passed a
		// null stream on (resource not found) and died with a NullPointerException, which games
		// do not catch: a game that probes for optional pictures never got past its start.
		if (is == null)
			throw new IOException("image not found");

		// Read PNG image from file
		PngImage png = new PngImage(is);

		final int pngWidth;
		int pngHeight;
		try {
			pngWidth = png.getWidth();
			pngHeight = png.getHeight();
		} catch (RuntimeException e) {
			throw new IOException("image not readable: " + e);
		}
		if (pngWidth <= 0 || pngHeight <= 0)
			throw new IOException("image not readable");
		surface = createSurface(pngWidth, pngHeight);
		png.setBuffer(surface.data);

		png.startProduction(new ImageConsumer() {
			private ColorModel cm;

			public void imageComplete(int status) {
				for (int i = 0; i < surface.data.length; i++) {
					surface.data[i] = cm.getRGB(surface.data[i]);
					//System.out.print(Integer.toHexString(surface.data[i]) + " ");
				}
			}

			public void setColorModel(ColorModel model) {
				cm = model;
			}

			public void setDimensions(int width, int height) {
			}

			public void setHints(int flags) {
			}

			public void setProperties(Hashtable props) {
			}

			public void setPixels(int x, int y, int w, int h, ColorModel model, byte[] pixels, int offset, int scansize) {
			}

			public void setPixels(int x, int y, int w, int h, ColorModel model, int[] pixels, int offset, int scansize) {
			}

		});

		setDimensions(pngWidth, pngHeight);
		isMutable = false;

		if (Logging.TRACE_ENABLED) {
			System.out.println("[DEBUG] VirtualImage.<init>(InputStream stream): errors while loading ? "
					+ png.hasErrors());
		}

	}

	public VirtualImage(int[] rgb, int width, int height, boolean processAlpha) { //throws IOException {

		this.imgWidth = width;
		this.imgHeight = height;

		surface = createSurface(width, height);

		// P(a, b) = rgb[a + b * width];
		int size = width * height;
		if (processAlpha) {
			for (int i = 0; i < size; i++) {
				if ((rgb[i] & 0xFF000000) != 0xFF000000)
					surface.data[i] = rgb[i]; // MYA Games: keep partial alpha, the blit blends it
				else {
					surface.data[i] = rgb[i];
				}
			}
		} else {
			for (int i = 0; i < size; i++) {
				surface.data[i] = rgb[i] | 0xFF000000;
			}
		}

		isMutable = false;

	}

	public VirtualImage(VirtualImage srcImage) {

		surface = createSurface(srcImage.getWidth(), srcImage.getHeight());

		int[] srcData = srcImage.surface.data;
		int[] destData = surface.data;

		System.arraycopy(srcData, 0, destData, 0, srcData.length);

		setDimensions(srcImage.getWidth(), srcImage.getHeight());
		isMutable = false;

	}

	/**
	 * Create a VirtualImage from a pre-existing surface (doesn't copy it)
	 * @param surface
	 */
	VirtualImage(VirtualSurface surface) {
		this.surface = surface;
		setDimensions(surface.getWidth(), surface.getHeight());
		isMutable = false;
	}

	VirtualImage(VirtualSurface srcSurface, int x, int y, int width, int height, int transform) {

		surface = transform(srcSurface, x, y, width, height, transform);
		setDimensions(surface.getWidth(), surface.getHeight());

		if (Logging.TRACE_ENABLED)
			System.out
					.println("[DEBUG] VirtualImage.<init>(Image image, int x, int y, int width, int height, int transform): not implemented yet");

	}

	public VirtualImage(Image image, int x, int y, int width, int height, int transform) {
		this(((VirtualImage) image).surface, x, y, width, height, transform);
		isMutable = false;
	}

	public void getRGB(int[] rgbData, int offset, int scanlength, int x, int y, int width, int height) {

		if (Logging.TRACE_ENABLED)
			System.out.println("[DEBUG] VirtualImage.getRGB(): rgbData[" + rgbData.length + "] offset=" + offset
					+ " scanlength=" + scanlength + " x=" + x + " y=" + y + " width=" + width + " height=" + height);

		if ((x < 0) || (y < 0) || ((x + width) > imgWidth) || ((y + height) > imgHeight)) {
			throw new IllegalArgumentException();
		}

		if ((width <= 0) || (height <= 0)) {
			return;
		}

		for (int b = y; b < y + height; b++) {
			for (int a = x; a < x + width; a++) {
				//System.out.println("[DEBUG]VirtualImage.getRGB(): a=" + a + "  b=" + b);
				rgbData[offset + (a - x) + (b - y) * scanlength] = surface.data[a + b * imgWidth];
				//rgbData[offset + (a - x) + (b - y) * scanlength] = P(a, b);
			}
		}

	}

	/*
	 * MYA Games: one clipped blit in C (MyaBlit) instead of MIDPath's per-pixel Java loops.
	 * Also fixes the original code: the anchor used the size of the whole image instead of the
	 * region, a region drew one extra column and row of its neighbour, the Graphics translation
	 * was added to the SOURCE position, and every transformed region allocated a new surface.
	 */
	private boolean render(Graphics g, int x_src, int y_src, int width, int height, int transform, int x, int y,
			int anchor) {

		if (x_src < 0 || y_src < 0 || width < 0 || height < 0 || (x_src + width) > surface.width
				|| (y_src + height) > surface.height || transform < 0 || transform > 7)
			return false;
		if (width == 0 || height == 0)
			return true;

		// size on screen: the rotations by 90 / 270 swap the sides
		int dw = transform >= 4 ? height : width;
		int dh = transform >= 4 ? width : height;

		x += g.getTranslateX();
		y += g.getTranslateY();

		if ((anchor & Graphics.BOTTOM) == Graphics.BOTTOM) {
			y -= dh;
		} else if ((anchor & Graphics.VCENTER) == Graphics.VCENTER) {
			y -= dh / 2;
		}

		if ((anchor & Graphics.RIGHT) == Graphics.RIGHT) {
			x -= dw;
		} else if ((anchor & Graphics.HCENTER) == Graphics.HCENTER) {
			x -= dw / 2;
		}

		VirtualGraphics vg = (VirtualGraphics) g;
		Rectangle clipRect = vg.clipRectangle;
		VirtualSurface destSurface = vg.getSurface();
		if (destSurface == null)
			return true;

		MyaBlit.blit(surface.data, 0, surface.width, x_src, y_src, width, height, transform, destSurface.data,
				destSurface.width, x, y, clipRect.xmin, clipRect.ymin, clipRect.xmax, clipRect.ymax, MyaBlit.ALPHA);

		return true;
	}

	public boolean render(Graphics g, int x, int y, int anchor) {
		return render(g, 0, 0, imgWidth, imgHeight, Sprite.TRANS_NONE, x, y, anchor);
	}

	protected boolean renderRegion(Graphics g, int x_src, int y_src, int width, int height, int transform, int x_dest,
			int y_dest, int anchor) {
		return render(g, x_src, y_src, width, height, transform, x_dest, y_dest, anchor);
	}

	private void copy(VirtualSurface srcSurface, int x_src, int y_src, int width, int height,
			VirtualSurface destSurface, int x_dest, int y_dest) {

		int srcOffset = y_src * srcSurface.width + x_src;
		int destOffset = y_dest * destSurface.width + x_dest;

		for (int y = 0; y < height; y++) {

			int srcPosition = srcOffset + y * srcSurface.width;
			int destPosition = destOffset + y * destSurface.width;

			for (int x = 0; x < width; x++) {
				destSurface.data[destPosition + x] = srcSurface.data[srcPosition + x];
			}
		}
	}

	public VirtualSurface transform(VirtualSurface srcSurface, int x_src, int y_src, int width, int height,
			int transform) {

		switch (transform) {

		case Sprite.TRANS_ROT90:
		case Sprite.TRANS_ROT180:
		case Sprite.TRANS_ROT270:
			return rotate(srcSurface, x_src, y_src, width, height, transform);
		case Sprite.TRANS_MIRROR:
			VirtualSurface destSurface = createSurface(width, height);
			copy(srcSurface, x_src, y_src, width, height, destSurface, 0, 0);
			mirror(destSurface, 0, 0, width, height);
			return destSurface;
		case Sprite.TRANS_MIRROR_ROT90:
		case Sprite.TRANS_MIRROR_ROT180:
		case Sprite.TRANS_MIRROR_ROT270:
			destSurface = createSurface(width, height);
			copy(srcSurface, x_src, y_src, width, height, destSurface, 0, 0);
			mirror(destSurface, 0, 0, width, height);
			return rotate(destSurface, 0, 0, width, height, transform);
		}

		return srcSurface;
	}

	public VirtualSurface rotate(VirtualSurface srcSurface, int x_src, int y_src, int width, int height, int transform) {
		switch (transform) {
		case Sprite.TRANS_MIRROR_ROT90:
		case Sprite.TRANS_ROT90:

			VirtualSurface destSurface = createSurface(height, width);
			int[] destData = destSurface.data;

			int srcOffset = y_src * srcSurface.width + x_src;

			for (int y = 0; y < height; y++) {

				int srcPosition = srcOffset + y * srcSurface.width;
				int destPosition = height - y - 1;

				for (int x = 0; x < width; x++) {
					destData[destPosition + x * height] = srcSurface.data[srcPosition + x];
				}

			}

			return destSurface;

		case Sprite.TRANS_MIRROR_ROT180:
		case Sprite.TRANS_ROT180:

			destSurface = createSurface(width, height);
			destData = destSurface.data;

			srcOffset = y_src * srcSurface.width + x_src;
			int destOffset = width * height - 1;

			for (int y = 0; y < height; y++) {

				int srcPosition = srcOffset + y * srcSurface.width;
				int destPosition = destOffset - y * width;

				for (int x = 0; x < width; x++) {
					destData[destPosition - x] = srcSurface.data[srcPosition + x];
				}

			}

			return destSurface;

		case Sprite.TRANS_MIRROR_ROT270:
		case Sprite.TRANS_ROT270:

			destSurface = createSurface(height, width);
			destData = destSurface.data;

			srcOffset = y_src * srcSurface.width + x_src;
			destOffset = (width - 1) * height;

			for (int y = 0; y < height; y++) {

				int srcPosition = srcOffset + y * srcSurface.width;
				int destPosition = destOffset + y;

				for (int x = 0; x < width; x++) {
					destData[destPosition - x * height] = srcSurface.data[srcPosition + x];
				}

			}

			return destSurface;

		}
		return null;
	}

	/**
	 * In place mirror transformation.
	 * @param srcImage
	 */
	public void mirror(VirtualSurface srcSurface, int x_src, int y_src, int width, int height) {

		int[] buffer = srcSurface.data;
		int offset = y_src * srcSurface.width + x_src;

		for (int y = 0; y < height; y++) {

			offset = y * srcSurface.width;

			for (int x = 0; x < width / 2; x++) {
				int tmp = buffer[offset + x];
				buffer[offset + x] = buffer[offset + width - 1 - x];
				buffer[offset + width - 1 - x] = tmp;
			}
		}

	}

	public boolean isMutable() {
		return isMutable;
	}

}
