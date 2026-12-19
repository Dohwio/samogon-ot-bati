// Генератор icon.ico из cover.jpg: кроп в квадрат + масштабирование, PNG-кадры.
package main

import (
	"bytes"
	"encoding/binary"
	"image"
	"image/draw"
	"image/jpeg"
	"image/png"
	"log"
	"os"
)

func main() {
	src, err := os.Open("cover.jpg")
	if err != nil {
		log.Fatal(err)
	}
	defer src.Close()
	img, err := jpeg.Decode(src)
	if err != nil {
		log.Fatal(err)
	}

	b := img.Bounds()
	w, h := b.Dx(), b.Dy()
	side := w
	if h < w {
		side = h
	}
	x0 := (w - side) / 2
	y0 := (h - side) / 2
	sq := image.NewRGBA(image.Rect(0, 0, side, side))
	draw.Draw(sq, sq.Bounds(), img, image.Pt(b.Min.X+x0, b.Min.Y+y0), draw.Src)

	sizes := []int{16, 32, 48, 64, 128, 256}
	var blobs [][]byte
	for _, s := range sizes {
		var buf bytes.Buffer
		if err := png.Encode(&buf, scaleNearest(sq, s)); err != nil {
			log.Fatal(err)
		}
		blobs = append(blobs, buf.Bytes())
	}

	out, err := os.Create("icon.ico")
	if err != nil {
		log.Fatal(err)
	}
	defer out.Close()

	// ICONDIR
	binary.Write(out, binary.LittleEndian, uint16(0))
	binary.Write(out, binary.LittleEndian, uint16(1)) // type: icon
	binary.Write(out, binary.LittleEndian, uint16(len(sizes)))

	offset := 6 + 16*len(sizes)
	for i, s := range sizes {
		wb := byte(0)
		if s < 256 {
			wb = byte(s)
		}
		out.Write([]byte{wb, wb, 0, 0}) // width, height, palette, reserved
		binary.Write(out, binary.LittleEndian, uint16(1))  // planes
		binary.Write(out, binary.LittleEndian, uint16(32)) // bpp
		binary.Write(out, binary.LittleEndian, uint32(len(blobs[i])))
		binary.Write(out, binary.LittleEndian, uint32(offset))
		offset += len(blobs[i])
	}
	for _, blob := range blobs {
		out.Write(blob)
	}
	log.Println("icon.ico готов:", offset, "байт")
}

func scaleNearest(src *image.RGBA, size int) *image.RGBA {
	dst := image.NewRGBA(image.Rect(0, 0, size, size))
	sw, sh := src.Bounds().Dx(), src.Bounds().Dy()
	for y := 0; y < size; y++ {
		sy := y * sh / size
		for x := 0; x < size; x++ {
			sx := x * sw / size
			dst.Set(x, y, src.RGBAAt(sx, sy))
		}
	}
	return dst
}
