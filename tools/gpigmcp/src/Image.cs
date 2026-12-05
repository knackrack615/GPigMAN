// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: BGRX8 frame (from frame.capture) -> JPEG or PNG with System.Drawing (GDI+).
// X8R8G8B8 in memory is B,G,R,X per pixel, which is GDI+ Format32bppRgb (alpha ignored).
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;

namespace GpigMcp
{
    public static class ImageEnc
    {
        public const int MaxSide = 8192;

        // Returns null on success (bytes in 'encoded'), else the reason.
        public static string Encode(byte[] bgrx, int w, int h, int stride, string format, int quality, int maxWidth,
                                    out byte[] encoded, out int outW, out int outH)
        {
            encoded = null; outW = w; outH = h;
            if (bgrx == null) return "no pixel data";
            if (w < 1 || h < 1 || w > MaxSide || h > MaxSide) return "bad frame size " + w + "x" + h;
            if (stride < w * 4 || stride % 4 != 0) return "bad stride " + stride;
            if ((long)stride * h > bgrx.Length) return "pixel data too short (" + bgrx.Length + " bytes for " + w + "x" + h + " stride " + stride + ")";
            GCHandle gh = GCHandle.Alloc(bgrx, GCHandleType.Pinned);
            try
            {
                using (Bitmap src = new Bitmap(w, h, stride, PixelFormat.Format32bppRgb, gh.AddrOfPinnedObject()))
                {
                    int tw = w, th = h;
                    if (maxWidth > 0 && w > maxWidth)
                    {
                        tw = maxWidth;
                        th = Math.Max(1, (int)Math.Round(h * (double)maxWidth / w));
                    }
                    using (Bitmap dst = new Bitmap(tw, th, PixelFormat.Format24bppRgb))
                    {
                        using (Graphics g = Graphics.FromImage(dst))
                        {
                            if (tw != w || th != h)
                            {
                                g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                                g.CompositingQuality = CompositingQuality.HighQuality;
                            }
                            else
                            {
                                g.InterpolationMode = InterpolationMode.NearestNeighbor;
                                g.PixelOffsetMode = PixelOffsetMode.Half;
                            }
                            g.CompositingMode = CompositingMode.SourceCopy;
                            g.DrawImage(src, new Rectangle(0, 0, tw, th), 0, 0, w, h, GraphicsUnit.Pixel);
                        }
                        using (MemoryStream ms = new MemoryStream())
                        {
                            if (format == "png") dst.Save(ms, ImageFormat.Png);
                            else
                            {
                                ImageCodecInfo codec = JpegCodec();
                                if (codec == null) return "no JPEG encoder in GDI+";
                                using (EncoderParameters ep = new EncoderParameters(1))
                                {
                                    ep.Param[0] = new EncoderParameter(System.Drawing.Imaging.Encoder.Quality, (long)quality);
                                    dst.Save(ms, codec, ep);
                                }
                            }
                            encoded = ms.ToArray();
                            outW = tw; outH = th;
                        }
                    }
                }
                return null;
            }
            catch (Exception e)
            {
                return "image encode failed: " + e.GetType().Name + ": " + e.Message;
            }
            finally
            {
                gh.Free();
            }
        }

        static ImageCodecInfo JpegCodec()
        {
            foreach (ImageCodecInfo c in ImageCodecInfo.GetImageEncoders())
                if (string.Equals(c.MimeType, "image/jpeg", StringComparison.OrdinalIgnoreCase)) return c;
            return null;
        }
    }
}
