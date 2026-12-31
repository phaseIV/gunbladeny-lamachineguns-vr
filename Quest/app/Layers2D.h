#pragma once
// The two pictures of the tile generator (behind and in front of the 3D), kept for the headset renderer to draw
#include "Graphics/Render2D.h"
#include "Model3/TileGenBuffer.h"

struct Layers2D : CRender2D
{
  using CRender2D::CRender2D;
  const uint32_t *Picture(int layer) const { return m_drawBuffers[layer] ? m_drawBuffers[layer]->data : nullptr; } // 512 x 384 RGBA, 496 wide shown
  Result Init(unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, UpscaleMode) override { return Result::OKAY; }
  void PreRenderFrame() override {}
  void RenderFrameBottom() override {}
  void RenderFrameTop() override {}
};
