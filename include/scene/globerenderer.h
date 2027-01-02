/**
 * @file      globerenderer.h
 * @brief     Draws the 3D scene through QRhi: sky, then the ellipsoid's imagery tiles, then the haze.
 * @details   Plan section 4.3. The renderer takes a QRhi, a command buffer and a render target and
 *            knows nothing of Qt Quick, so the same code draws into GlobeSceneItem's texture and into
 *            an offscreen image in tests. P2 records these passes, in one render pass:
 *            - 1 Sync: the caller hands over a FrameInput, a copy of the camera and the frame;
 *            - 2 Upload: tile images into a texture array, kUploadBytesPerFrame per frame; a tile
 *              whose image is not on the GPU draws its nearest ancestor's (parent while loading);
 *            - 10 Sky (first, behind everything): space, stars and the atmosphere rim from orbit, the
 *              vertical sky gradient near the ground (design spec section 12);
 *            - 3 Terrain: the ellipsoid tiles, one shared 65 x 65 grid with skirts, imagery over the
 *              ocean shading, the 30 degree graticule from orbit, haze with distance; in the flat
 *              frame, one ground plane with a grid at the scale bar's step. With a height provider
 *              (P3) the vertex shader lifts every grid vertex by the tile's height texel (an RGBA32F
 *              array of 65 x 65 tiles: height, apron weight), exaggerated about the base height,
 *              and the skirt reaches below the tile's lowest point;
 *            - every added ScenePass (scenepass.h: the network, later the mesh and particles);
 *            - the haze line at the horizon, over the terrain;
 *            - 11 Resolve: the target is single-sampled in P2, so there is nothing to resolve.
 *            Depth is reversed (1 near, 0 far) with an infinite far plane in perspective, cleared to
 *            0 and tested Greater, in a D32F target where the device has one.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_GLOBERENDERER_H
#define OPENSWMMVIS_SCENE_GLOBERENDERER_H

#include "scene/scenecameramodel.h"
#include "scene/tilepyramid.h"

#include <QHash>
#include <QImage>

#include <memory>
#include <vector>

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiGraphicsPipeline;
class QRhiRenderPassDescriptor;
class QRhiRenderTarget;
class QRhiResourceUpdateBatch;
class QRhiSampler;
class QRhiShaderResourceBindings;
class QRhiTexture;
class QRhiTextureRenderTarget;

namespace openswmmvis::scene
{

/*!
 * \struct TileImage
 * \brief One tile's imagery, ready to upload: a mip chain of premultiplied RGBA8 images, 256 px
 *        down to 1 px. Transparent where only the ocean shading shows.
 */
struct TileImage {
    std::vector<QImage> levels; ///< Format_RGBA8888_Premultiplied, level 0 = 256 x 256.
    /*!
     * \brief P5.3 (R1): the terrain mask, Format_Grayscale8 at 256 x 256, white where the tile
     *        lies under a 2D mesh and the terrain is not drawn; null where nothing is masked.
     */
    QImage mask;
    /*!
     * \brief I3b (owner 2026-12-11): the mesh bed's image, the ground decal's (globe_tile_decal
     *        .frag), as a mip chain like levels; empty where it is the tiles' image. A layer
     *        draped on the bed alone, or on the plane or a terrain alone, makes them differ
     *        (BasemapTileSource::Layer::onTiles, onBed).
     */
    std::vector<QImage> bedLevels;
    /*!
     * \brief Owner 2026-12-12 (the layer tree's order counts): the image of the layers above the
     *        2D mesh in the tree, painted over the mesh's cells after they draw (the ground decal
     *        pipeline in its over mode), as a mip chain like levels; empty while no layer is.
     */
    std::vector<QImage> overLevels;
    /*!
     * \brief Online terrain: the tile's heights in meters, row by row from its north-west pixel,
     *        when its layer holds heights (BasemapTileSource::Layer::heights); such a tile has no
     *        images. Empty in an imagery tile, and where the service has no data.
     */
    std::vector<float> heights;

    /*! \brief The mip chain of \p image, scaled to 256 x 256 first; \p mask scaled the same;
     *         \p bed, when not null, the bed's chain (bedLevels); \p over, when not null, the
     *         chain over the mesh (overLevels). */
    static std::shared_ptr<const TileImage> fromImage(const QImage &image,
                                                      const QImage &mask = QImage(),
                                                      const QImage &bed = QImage(),
                                                      const QImage &over = QImage());
};

/*!
 * \struct HeightTile
 * \brief One tile's heights for the vertex shader (P3): 65 x 65 texels, row 0 at the north edge,
 *        each (height in meters over the ellipsoid, apron weight 0-1, slope east, slope north).
 *        Where the terrain has no data the height is 0 and the weight 0; within kApronCells of such
 *        a cell the weight ramps up, so the relief feathers down to the ellipsoid instead of
 *        ending in a cliff. The slopes (m/m) are central differences of the heights for the
 *        hillshade (P3.3); 0 where the terrain has no data.
 */
struct HeightTile {
    static constexpr int kSize = 65;    ///< Texels along an edge: the grid's vertices.
    static constexpr int kChannels = 4; ///< RGBA32F.
    std::vector<float> texels;          ///< kSize * kSize * kChannels.
    float minHeight = 0.0f;             ///< Of the weighted heights.
    float maxHeight = 0.0f;
    bool anyValid = false; ///< Some texel has data.
    /*! \brief Its gaps wait for online terrain: the provider replaces it once that is there, as
     *         long as frames ask for it. */
    bool waiting = false;

    [[nodiscard]] float height(int i, int j) const
    {
        return texels[size_t((j * kSize + i) * kChannels)];
    }
    [[nodiscard]] float weight(int i, int j) const
    {
        return texels[size_t((j * kSize + i) * kChannels + 1)];
    }
    [[nodiscard]] float slopeEast(int i, int j) const
    {
        return texels[size_t((j * kSize + i) * kChannels + 2)];
    }
    [[nodiscard]] float slopeNorth(int i, int j) const
    {
        return texels[size_t((j * kSize + i) * kChannels + 3)];
    }
};

/*!
 * \class HeightTileProvider
 * \brief Where the renderer gets heights (P3); TerrainTileSource, or a test's fixed tiles.
 * \details Called from the thread that renders; implementations are thread-safe. A negative
 *          maxDataZoom() means no heights at all.
 */
class HeightTileProvider
{
public:
    virtual ~HeightTileProvider() = default;
    virtual std::shared_ptr<const HeightTile> heightTile(const TileId &tile, bool request) = 0;
    [[nodiscard]] virtual int maxDataZoom() const = 0;
    /*! \brief The highest maxHeight of the tiles cached since the last revision; 0 without any. */
    [[nodiscard]] virtual double maxCachedHeight() const = 0;
    [[nodiscard]] virtual quint64 revision() const = 0;
    virtual void endFrame() {}
};

/*!
 * \class TileImageProvider
 * \brief Where the renderer gets tile imagery; BasemapTileSource, or a test's fixed images.
 * \details Called from the thread that renders; implementations are thread-safe.
 */
class TileImageProvider
{
public:
    virtual ~TileImageProvider();
    /*!
     * \brief The image of \p tile, or null when it is not ready.
     * \param request Ask for it when it is not ready.
     */
    virtual std::shared_ptr<const TileImage> tileImage(const TileId &tile, bool request) = 0;
    /*! \brief The deepest zoom with imagery of its own; deeper tiles draw an ancestor's. */
    [[nodiscard]] virtual int maxDataZoom() const = 0;
    /*! \brief Changes whenever images already handed out are no longer current. */
    [[nodiscard]] virtual quint64 revision() const = 0;
    /*!
     * \brief The frame's tileImage() calls are complete: send the requests it made, in its
     *        order, and forget requests no frame makes any more.
     */
    virtual void endFrame() {}
};

class ScenePass;

/*!
 * \class GlobeRenderer
 * \brief The scene's QRhi passes. Created and used on the render thread.
 */
class GlobeRenderer
{
public:
    static constexpr int kGridSize = 65;              ///< Vertices along a tile's edge.
    static constexpr int kHeightSlots = 256;          ///< Height tiles on the GPU (P3); 68 KB each.
    static constexpr int kHeightUploadsPerFrame = 48; ///< Height tiles uploaded per frame (3.2 MB).
    /// Tile images on the GPU: kMaxTiles plus the ancestors drawn while they load.
    static constexpr int kTextureSlots = 384;
    static constexpr int kMaxTiles = 240; ///< Most tiles one frame draws.
    /// Byte budget of pass 2; a tile with its mips is 341 KB.
    static constexpr qint64 kUploadBytesPerFrame = 12ll << 20;
    /// Device pixels a tile's edge may span: a texel per pixel.
    static constexpr double kMaxTileEdgePixels = 256.0;

    /*!
     * \struct FrameInput
     * \brief What one frame draws: pass 1's copy of the camera and the scene settings.
     */
    struct FrameInput {
        CameraView view;               ///< The camera; viewport in logical pixels.
        bool globe = true;             ///< Earth-centered world; false = the flat frame.
        double eyeAltitude = 1000.0;   ///< Eye above the surface, world units.
        double range = 1000.0;         ///< Eye to target, world units.
        Vec3d target;                  ///< Where the view axis meets the surface.
        Vec3d zenith{0.0, 0.0, 1.0};   ///< Unit local up at the eye.
        double devicePixelRatio = 1.0; ///< Device pixels per logical pixel.
        double gridStep = 0.0;         ///< Flat frame: grid spacing in canvas units (0 = none).
        double exaggeration = 1.0;     ///< P3: heights are scaled by this about baseHeight.
        double baseHeight = 0.0;       ///< P3: the height exaggeration works about (R6), meters.
        bool hillshade = true;      ///< P3: light the relief (sun at 315 degrees, 45 degrees up).
        bool elevationTint = false; ///< P3: the hypsometric tint under the imagery's alpha.
        /// The ground's opacity, 0-1: how much it hides what lies under it (owner 2026-12-12).
        /// The tiles are solid; NetworkPass draws the hidden pieces at 1 - this.
        double opacity = 1.0;
        /// P4.7 (R23): the world's look under the imagery (the globe's ocean shading, the flat
        /// frame's ground); false: surfaceColor. The app passes its document's setting (off by
        /// default); the renderer's own default keeps the world.
        bool worldBasemap = true;
        QColor surfaceColor = Qt::white; ///< R23: opaque; shown without the world.
        /// P4.9 (R30): the sun that lights the relief and the network's solids: degrees
        /// clockwise from north, degrees above the horizon, and the Lambert share of the shading
        /// (the rest is ambient; 0 is flat).
        double sunAzimuth = 315.0;
        double sunAltitude = 45.0;
        double shadingStrength = 0.65;
        /// R38: a factor on what the sun lights (the relief and the mesh while the hillshade is
        /// on, the network's solids always); 1 as R30 drew it.
        double sunBrightness = 1.0;
        /// Owner 2026-12-10 (imagery on the Ground): the Ground is the 2D mesh bed, so the tiles
        /// stand on the flat plane under the mesh and each tile paints the ground's color and its
        /// imagery onto the ground under every pixel instead (globe_tile_decal.frag), the mesh at
        /// its bed and its skirt included (the skirt is ground then: the cells' colors leave it);
        /// meshBedTop is the bed's highest displayed point (meters), the decal's reach.
        bool meshBedGround = false;
        double meshBedTop = 0.0;
        /// Owner 2026-12-12 (the layer tree's order counts): some imagery layer lies above the 2D
        /// mesh in the tree (TileImage::overLevels), so after the mesh's cells draw each tile
        /// paints that image onto the ground under every pixel (globe_tile_decal.frag in its over
        /// mode, right after setOverImageryAnchor()'s pass); on the globe, in the decal target.
        bool imageryOverMesh = false;
    };

    /*!
     * \struct Stats
     * \brief What the last frame did, for tests and the measurements of the P2 gate.
     */
    struct Stats {
        int tilesSelected = 0;      ///< Tiles the view chose.
        int tilesOwnImage = 0;      ///< Of those, drawn with their own image.
        int tilesAncestor = 0;      ///< Drawn with an ancestor's image (parent while loading).
        int tilesBare = 0;          ///< Drawn with no image (ocean shading only).
        int uploads = 0;            ///< Images uploaded this frame.
        qint64 uploadBytes = 0;     ///< Bytes of those images, every mip level.
        bool budgetReached = false; ///< The tile selection stopped at kMaxTiles.
        bool pending = false;   ///< Ready images were left to the next frame by the upload budget.
        int heightTilesOwn = 0; ///< P3: tiles drawn with their own height tile.
        int heightTilesAncestor = 0;    ///< P3: drawn with an ancestor's heights while loading.
        double heightTexelMeters = 0.0; ///< P3: height texel spacing at the target, deepest level.
        double heightTexelsPerPixel = 0.0; ///< P3: height texels per device pixel at the target.
        double recordMs = 0.0;             ///< CPU time to record the frame.
        double gpuMs = 0.0;      ///< GPU time of the last completed frame, from QRhi timestamps
                                 ///< (QSG_RHI_PROFILE=1); 0 without them.
        qint64 finishedAtNs = 0; ///< When recording finished: std::chrono::steady_clock, ns.
        bool decal = false;      ///< Owner 2026-12-10 (M5): the frame drew the ground decal pass.
        /// Owner 2026-12-10: the tiles painted the ground's color and imagery onto the ground as
        /// a decal (FrameInput::meshBedGround, on the globe).
        bool groundDecal = false;
        /// Owner 2026-12-12: the tiles painted the imagery over the mesh (FrameInput::imageryOverMesh).
        bool overDecal = false;
    };

    GlobeRenderer();
    ~GlobeRenderer();
    GlobeRenderer(const GlobeRenderer &) = delete;
    GlobeRenderer &operator=(const GlobeRenderer &) = delete;

    /*! \brief Where imagery comes from; null draws the ocean shading only. Not owned. */
    void setImageProvider(TileImageProvider *provider) { m_provider = provider; }
    /*! \brief Where heights come from (P3); null draws the ellipsoid. Not owned. */
    void setHeightProvider(HeightTileProvider *provider) { m_heightProvider = provider; }

    /*! \brief Draws \p pass in every frame after the tiles (scenepass.h). Owned from here on. */
    void addPass(std::unique_ptr<ScenePass> pass);
    /*!
     * \brief Owner 2026-12-12: the pass whose paint the imagery over the mesh follows
     *        (FrameInput::imageryOverMesh): the 2D mesh's MeshPass. The imagery is painted in the
     *        decal target right after this pass's decal (or before the first decal pass after it,
     *        when its cells drew as part of the ground), so it covers the cells and nothing drawn
     *        later; null (the default) paints it after every decal pass.
     */
    void setOverImageryAnchor(const ScenePass *pass) { m_overAnchor = pass; }
    /*!
     * \brief Step F (2026-12-17), for tests: whether the mesh's paints may use the decal
     *        target's stencil (a frame depth made by newFrameDepth has one where the device
     *        does) so each takes a pixel once; false paints without it, the depth's format kept.
     *        True by default.
     */
    void setDecalStencilForTests(bool on) { m_decalStencilWanted = on; }
    /*!
     * \brief Depth format (2026-12-19): a new frame depth texture of \p size for \p rhi (not
     *        created), D32FS8 where the device has it, else D32F. The decal target takes the
     *        frame depth's own format, so the pipelines built for the frame fit it after the
     *        decal paints; a frame whose depth has no stencil paints without one.
     */
    static QRhiTexture *newFrameDepth(QRhi *rhi, const QSize &size);

    /*!
     * \brief Records one frame into \p target: begins and ends its render pass.
     * \param rhi     The device; a change releases every resource made on the previous one.
     * \param commands The frame's command buffer.
     * \param target  Color RGBA8 plus a depth attachment; its render pass descriptor is the one the
     *                pipelines are built against.
     * \param updates Resource updates the caller wants recorded first, or null.
     * \return False when a pipeline or resource could not be made.
     */
    bool render(QRhi *rhi, QRhiCommandBuffer *commands, QRhiRenderTarget *target,
                const FrameInput &input, QRhiResourceUpdateBatch *updates = nullptr);

    /*! \brief What the last frame did. */
    [[nodiscard]] const Stats &stats() const { return m_stats; }

    /*! \brief Releases every GPU resource. */
    void release();

private:
    struct Slot {
        TileId tile;
        quint64 lastFrame = 0;
        quint64 revision = 0; ///< Imagery: the provider's revision its image came from.
        bool waiting = false; ///< Heights: HeightTile::waiting of the tile it holds.
    };

    bool ensureResources(QRhiRenderPassDescriptor *descriptor);
    /*!
     * \brief Owner 2026-12-10 (M5): the decal target over \p color (the frame's, kept) with a
     *        depth texture of its own, and the pipeline that copies \p depth (the terrain's) into
     *        it; remade when the color or its size changes.
     */
    bool ensureDecalTarget(QRhiTexture *color, QRhiTexture *depth);
    /*!
     * \brief Owner 2026-12-10 (imagery on the Ground): the pipeline that paints each tile's
     *        imagery onto the ground under every pixel (globe_tile_decal.vert/frag) in the decal
     *        target, reading \p depth (the terrain's); remade when the depth or the target changes.
     */
    bool ensureGroundDecal(QRhiTexture *depth);
    /*!
     * \brief I3b: an image array beside the tiles' (m_bedImagery, the bed images'; owner
     *        2026-12-12: m_overImagery, the images over the mesh), made the first frame it is
     *        wanted: every slot is dropped then, so each tile uploads again with that image, and
     *        the decal's bindings are remade over the new array.
     */
    bool ensureSideImagery(std::unique_ptr<QRhiTexture> &array, QRhi *rhi,
                           QRhiResourceUpdateBatch *updates);
    int slotFor(const TileId &tile) const;
    int allocateSlot(const TileId &tile);
    int heightSlotFor(const TileId &tile) const;
    int allocateHeightSlot(const TileId &tile);
    void writeTileUniforms(QRhiResourceUpdateBatch *updates, int index, const TileId &tile,
                           int slot, const TileId &imageTile, int heightSlot,
                           const TileId &heightTile, const HeightTile *heights,
                           const FrameInput &input);
    void writeFrameUniforms(QRhiResourceUpdateBatch *updates, const FrameInput &input, QRhi *rhi);

public:
    /*!
     * \brief R30: the unit direction to the sun in a local east-north-up frame, from
     *        FrameInput::sunAzimuth (clockwise from north) and sunAltitude.
     */
    [[nodiscard]] static Vec3d sunDirection(const FrameInput &input);
    /*!
     * \brief Owner 2026-12-09/10: how far the terrain goes back from the eye under a 2D mesh on
     *        the ground (the half mask's rule in globe_tile.frag, the decal's in mesh_cells.frag):
     *        writes meters (exaggerated as the relief is), the share of the distance and the
     *        orthographic depth per meter (0 in perspective) at \p at[0..2].
     */
    static void putDrapeMargin(float *at, const FrameInput &input);

private:
    void writeSkyUniforms(QRhiResourceUpdateBatch *updates, const FrameInput &input, QRhi *rhi);

    TileImageProvider *m_provider = nullptr;
    HeightTileProvider *m_heightProvider = nullptr;
    QRhi *m_rhi = nullptr;
    QRhiRenderPassDescriptor *m_descriptor = nullptr;
    std::vector<quint32> m_descriptorFormat;

    std::unique_ptr<QRhiBuffer> m_gridVertices;
    std::unique_ptr<QRhiBuffer> m_gridIndices;
    std::unique_ptr<QRhiBuffer> m_tileUniforms;
    std::unique_ptr<QRhiBuffer> m_frameUniforms;
    std::unique_ptr<QRhiBuffer> m_skyUniforms;
    std::unique_ptr<QRhiTexture> m_imagery;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiTexture> m_heights; ///< P3: RGBA32F array, kHeightSlots x 65 x 65.
    std::unique_ptr<QRhiSampler> m_heightSampler;
    std::unique_ptr<QRhiTexture> m_masks; ///< P5.3: R8 array parallel to m_imagery's slots.
    std::unique_ptr<QRhiSampler> m_maskSampler;
    /// I3b: the mesh bed's images (TileImage::bedLevels), an RGBA8 array parallel to m_imagery's
    /// slots that the ground decal reads at its binding 2; null until the decal is first wanted.
    std::unique_ptr<QRhiTexture> m_bedImagery;
    /// Owner 2026-12-12 (the layer tree's order counts): the images over the mesh
    /// (TileImage::overLevels), an RGBA8 array parallel to m_imagery's slots that the ground decal
    /// pipeline paints after the mesh in its over mode; null until first wanted.
    std::unique_ptr<QRhiTexture> m_overImagery;
    /// The frame block again with clip.z = 1 (the decal's over mode): the decal's bindings take a
    /// plain uniform buffer at binding 1, so the mode is a second buffer, not an offset.
    std::unique_ptr<QRhiBuffer> m_overFrameUniforms;
    std::unique_ptr<QRhiShaderResourceBindings> m_tileBindings;
    std::unique_ptr<QRhiShaderResourceBindings> m_skyBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_tilePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_skyPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_hazePipeline;
    /// Owner 2026-12-10 (M5): the decal target: the frame's color texture kept, a depth texture
    /// of its own that starts as a copy of the terrain's (depth_copy.frag samples the frame's).
    std::unique_ptr<QRhiTexture> m_decalDepth;
    std::unique_ptr<QRhiTextureRenderTarget> m_decalTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> m_decalDescriptor;
    std::unique_ptr<QRhiSampler> m_depthSampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_depthCopyBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_depthCopyPipeline;
    QRhiTexture *m_decalColor = nullptr;  ///< The frame's color the decal target was made over.
    QRhiTexture *m_decalSource = nullptr; ///< The terrain depth the copy's bindings read.
    /// Owner 2026-12-10 (imagery on the Ground): the imagery decal's bindings (the tile and frame
    /// blocks, the imagery, the terrain's depth) and pipeline, against the decal target.
    std::unique_ptr<QRhiShaderResourceBindings> m_groundDecalBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_groundDecalPipeline;
    QRhiTexture *m_groundDecalDepth = nullptr;
    QRhiRenderPassDescriptor *m_groundDecalDescriptor = nullptr;
    /// Owner 2026-12-12: the over mode's bindings (m_overFrameUniforms, m_overImagery) for the
    /// same pipeline, and the pass the over imagery is painted after (setOverImageryAnchor).
    std::unique_ptr<QRhiShaderResourceBindings> m_overDecalBindings;
    const ScenePass *m_overAnchor = nullptr;
    bool m_decalStencilWanted = true; ///< Step F: setDecalStencilForTests.
    quint32 m_gridIndexCount = 0;
    quint32 m_tileStride = 0;
    quint32 m_skyStride = 0;
    bool m_gridUploaded = false;

    std::vector<Slot> m_slots; ///< Slot 0 is the transparent image.
    QHash<TileId, int> m_slotOfTile;
    std::vector<Slot> m_heightSlots; ///< Slot 0 is all zeros (the ellipsoid).
    QHash<TileId, int> m_heightSlotOfTile;
    quint64 m_frame = 0;
    quint64 m_providerRevision = 0;
    quint64 m_heightRevision = 0;
    Stats m_stats;
    std::vector<std::unique_ptr<ScenePass>> m_passes;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_GLOBERENDERER_H
