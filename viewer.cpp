/*
 * View data from a FITS file
 *
 * I copied some code (the lines for reading a fits file) from
 * https://github.com/lpsinger/healpixviewer
 *
 * Author Seb James
 * Date 2024/10/04
 */

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <iostream>
#include <sstream>
#include <cmath>
#include <chealpix.h>

import sm.config;
import sm.interval;
import sm.vvec;
import sm.vec;
import sm.quaternion;
import sm.geometry;
import sm.healpix_bare;

import mplot.visual;
import mplot.txtvisual;
import mplot.colourbarvisual;
import mplot.healpixvisual;
import mplot.sphericalprojectionvisual;
import mplot.unicode;

int main (int argc, char** argv)
{
    // Pass a path to a fits file on the cmd line
    std::string fitsfilename("");
    if (argc > 1) { fitsfilename = std::string(argv[1]); }
    if (fitsfilename.empty()) {
        std::cout << "Usage: " << argv[0] << " path/to/fitsfile" << std::endl;
        return -1;
    }

    // Read data from the fits file
    char coordsys[80]; // Might be "C" or "GALACTIC". Not sure what to do with this though!
    char ordering[80]; // NESTED
    // read_healpix_map comes from chealpix. It allocates memory
    long nside_long = 0;
    float* hpmap = read_healpix_map (fitsfilename.c_str(), &nside_long, coordsys, ordering);
    if (!hpmap) {
        std::cout << "Failed to read the healpix map at " << fitsfilename << std::endl;
        return -1;
    }
    int64_t nside = static_cast<int64_t>(nside_long);

    // Visualization parameters that might be set from JSON config
    int32_t order_reduce = 0;
    bool use_relief = false;
    std::string colourmap_type = "plasma";
    auto colourmap_input_range = sm::interval<float>::search_initialized(); // use value to indicate autoscaling
    auto reliefmap_input_range = sm::interval<float>::search_initialized();
    sm::interval<float> reliefmap_output_range (0, 0.1f);

    // Access config if it exists
    std::string conf_file = fitsfilename + ".json";
    std::cout << "Attempt to read JSON config at " << conf_file << "...\n";
    sm::config conf (conf_file);
    if (conf.ready) {
        // Allow command line overrides. e.g. viewer file.fits -co:colourmap_type=viridis
        conf.process_args (argc, argv);
        order_reduce = conf.get<int32_t> ("order_reduce", 0);
        use_relief = conf.get<bool> ("use_relief", false);
        colourmap_type = conf.get<std::string> ("colourmap_type", "plasma");
        sm::vvec<float> tmp_vvec = conf.get_vvec<float> ("colourmap_input_range");
        if (tmp_vvec.size() == 2) {
            colourmap_input_range.set (tmp_vvec[0], tmp_vvec[1]);
            reliefmap_input_range.set (tmp_vvec[0], tmp_vvec[1]);
        }
        tmp_vvec = conf.get_vvec<float> ("reliefmap_input_range");
        if (tmp_vvec.size() == 2) { reliefmap_input_range.set (tmp_vvec[0], tmp_vvec[1]); }
        tmp_vvec = conf.get_vvec<float> ("reliefmap_output_range");
        if (tmp_vvec.size() == 2) { reliefmap_output_range.set (tmp_vvec[0], tmp_vvec[1]); }
    }

    // Now convert nside to order and check order_reduce
    int32_t ord = 0;
    int32_t _n = nside;
    while ((_n >>= 1) != 0) { ++ord; } // Finds order as long as nside is a square (which it will be)
    if (ord - order_reduce < 1) { throw std::runtime_error ("Can't drop order that much"); }

    // Create a visual scene/window object
    mplot::Visual v(1024, 768, "Healpix FITS file viewer");
    v.setSceneTrans (sm::vec<float,3>{ float{-0.426631}, float{-0.0724217}, float{-5.00001} });
    v.setSceneRotation (sm::quaternion<float>{ float{0.5}, float{-0.5}, float{-0.5}, float{-0.5} });
    // Change the coordinate axes labels from their defaults
    namespace uc = mplot::unicode;
    v.updateCoordLabels (uc::toUtf8 (uc::lambda) + std::string("=0"),
                         uc::toUtf8 (uc::lambda) + std::string("=") + uc::toUtf8 (uc::pi) + std::string("/2"),
                         std::string("N"));

    // Create a HealpixVisual
    auto hpv = std::make_unique<mplot::HealpixVisual<float>> (sm::vec<float>{0,0,0});
    hpv->set_parent (v.get_id());
    hpv->set_order (ord - order_reduce);
    // Could set radius in hpv if required, but seems simplest to leave it always as 1

    // Convert the data read by read_healpix_map to nest ordering if necessary and write into the
    // healpix visual's pixeldata
    float downdivisor = std::pow(4, order_reduce);
    float downmult = 1.0f / downdivisor;
    hpv->pixeldata.resize (hpv->n_pixels());
    if (ordering[0] == 'R') { // R means ring ordering
        for (int64_t i_nest = 0; i_nest < 12 * nside * nside; i_nest++) {
            int64_t i_ring = sm::hp::nest2ring (nside, i_nest);
            int64_t i_nest_down = i_nest >> (2 * order_reduce);
            hpv->pixeldata[i_nest_down] += hpmap[i_ring] * downmult;
        }
    } else { // Assume NEST ordering, so simply copy
        for (int64_t i_nest = 0; i_nest < 12 * nside * nside; i_nest++) {
            int64_t i_nest_down = i_nest >> (2 * order_reduce);
            hpv->pixeldata[i_nest_down] += hpmap[i_nest] * downmult;
        }
    }
    // Can now free the memory read by read_healpix_map
    free (hpmap);

    std::cout << "pixeldata range: " << hpv->pixeldata.range() << std::endl;

    // Use relief to visualize?
    hpv->relief = use_relief;

    hpv->colourScale.reset();
    hpv->reliefScale.reset();

    // Set a colour map
    hpv->cm.setType (colourmap_type);

    // Automatically or manually compute colour scaling:
    if (colourmap_input_range.min == std::numeric_limits<float>::max()
        && colourmap_input_range.max == std::numeric_limits<float>::lowest()) {
        // Auto scale colur
        hpv->colourScale.do_autoscale = true;
    } else {
        hpv->colourScale.do_autoscale = false;
        hpv->colourScale.compute_scaling (colourmap_input_range.min, colourmap_input_range.max);
    }

    // Determine whether to autoscale or use users config for relief map scaling output range
    if (reliefmap_output_range.min == std::numeric_limits<float>::max()
        && reliefmap_output_range.max == std::numeric_limits<float>::lowest()) {
        hpv->reliefScale.output_range.set (0, 0.1f);
    } else {
        hpv->reliefScale.output_range.set (reliefmap_output_range.min, reliefmap_output_range.max);
    }

    // Determine whether to autoscale or use users scaling for relief map scaling input range
    if (reliefmap_input_range.min == std::numeric_limits<float>::max()
        && reliefmap_input_range.max == std::numeric_limits<float>::lowest()) {
        hpv->reliefScale.do_autoscale = true;
    } else {
        hpv->reliefScale.do_autoscale = false;
        hpv->reliefScale.compute_scaling (reliefmap_input_range.min, reliefmap_input_range.max);
    }

    // Finalize and add the model to the mplot::Visual scene
    hpv->finalize();
    auto hpvp = v.addVisualModel (hpv);

    // VisualModel 2. A text-only VisualModel for some descriptive text
    std::stringstream ss;
    constexpr bool centre_horz = false;
    auto pord = ord - order_reduce;
    ss << ord << (ord == 1 ? "st" : (ord == 2 ? "nd" : (ord == 3 ? "rd" : "th")))
       << " order HEALPix data from " << fitsfilename << " plotted at "
       << pord << (pord == 1 ? "st" : (pord == 2 ? "nd" : (pord == 3 ? "rd" : "th"))) << " order (colourmap: "
       << hpvp->cm.getTypeStr() << ")";
    auto tv = std::make_unique<mplot::TxtVisual<>> (ss.str(), sm::vec<float>{-1,1.3,0},
                                                    mplot::TextFeatures{0.05f, centre_horz});
    tv->set_parent (v.get_id());
    tv->twodimensional (true);
    tv->finalize();
    v.addVisualModel (tv);

    // VisualModel 3. Add a colour bar
    auto cbv =  std::make_unique<mplot::ColourBarVisual<float>>(sm::vec<float>{1.5,0,0});
    cbv->set_parent (v.get_id());
    cbv->orientation = mplot::colourbar_orientation::vertical;
    cbv->tickside = mplot::colourbar_tickside::right_or_below;
    // Copy colourmap and scale from HealpixVisual to colourbar visual:
    cbv->cm = hpvp->cm;
    cbv->scale = hpvp->colourScale;
    cbv->finalize();
    v.addVisualModel (cbv);

    // The inverse of the initial rotation of the scene
    sm::quaternion<float> qii = v.getSceneRotation().inverse();

    // Lastly, an optional 2D projection (no relief)
    std::string projection_type = conf.get<std::string>("projection", "");
    mplot::SphericalProjectionVisual<float>* spvp = nullptr;
    if (!projection_type.empty()) {

        // Get params from json
        sm::geometry::spherical_projection::type ptype = sm::geometry::spherical_projection::type::equirectangular;
        if (projection_type == "mercator") {
            ptype = sm::geometry::spherical_projection::type::mercator;
        } else if (projection_type == "cassini") {
            ptype = sm::geometry::spherical_projection::type::cassini;
        } else if (projection_type == "equirectangular") {
            // ptype already set
        } else {
            std::cout << "Unknown projection " << projection_type << ", reverting to equirectangular\n";
            projection_type = "equirectangular";
        }
        sm::vec<float> ppos = conf.get_vec<float, 3>("projection_position");

        // Create data for 2D projection (latitude-longitude and a copy of the colours)
        sm::vvec<std::array<float, 3>> hpvcolours (hpvp->pixeldata.size(), mplot::colour::crimson);
        sm::vvec<sm::vec<float, 2>> latlong (hpvp->pixeldata.size());
        for (uint32_t i = 0; i < hpvp->pixeldata.size(); ++i) {
            // ang.theta is co-latitude (and needs re-casting to be longitude), ang.phi is a longitude
            sm::hp::t_ang ang = sm::hp::nest2ang (hpvp->get_nside(), i);
            // ang.theta is pi for the South pole and 0 for the North pole
            // latitude should be in range -pi/2 (S) < lat <= pi/2 (N)
            float _lat = (sm::mathconst<float>::pi - ang.theta) - sm::mathconst<float>::pi_over_2;
            latlong[i] = { _lat, static_cast<float>(ang.phi) };
            hpvcolours[i] = hpvp->cm.convert (hpvp->colourScale.transform_one (hpvp->pixeldata[i]));
        }

        // Make the SphericalProjectionVisual
        auto spv = std::make_unique<mplot::SphericalProjectionVisual<float>> (ppos);
        spv->set_parent (v.get_id());
        spv->twodimensional (true);
        spv->proj_type = ptype;
        spv->latlong = latlong;
        spv->colour = hpvcolours;
        spv->radius = conf.get<float> ("projection_radius", 1.0f);
        spv->finalize();
        spvp = v.addVisualModel (spv);
        auto ext = spvp->extents();
        spvp->addLabel (projection_type + std::string(" projection"),
                        sm::vec<>{ ext[0].min, ext[1].min - 0.16f, 0.0f }, mplot::TextFeatures(0.08f));
    }

    v.render();

    while (!v.readyToFinish()) {
        v.waitevents (0.018);
        if (spvp != nullptr) {
            // What's the rotation of the scene now?
            sm::quaternion<float> qr = v.getSceneRotation();
            sm::quaternion<float> q = qii * qr;
            q.renormalize();
            if (q != spvp->get_rotation() && v.state.test (mplot::visual_state::mouseButtonLeftPressed) == false) {
                spvp->set_rotation (qii * qr);
                spvp->reinit();
                v.render();
            }
        }
    }
    return 0;
}
