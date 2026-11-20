// Copyright (c) 2022 GeometryFactory (France).
// All rights reserved.
//
// This file is part of CGAL (www.cgal.org).
//
// $URL$
// $Id$
// SPDX-License-Identifier: GPL-3.0-or-later OR LicenseRef-Commercial
//
//
// Author(s)     : Hossam Saeed
//

#ifndef VESPA_SHYX_CUSTOM_INTERPOLATED_CORRECTED_CURVATURES_H
#define VESPA_SHYX_CUSTOM_INTERPOLATED_CORRECTED_CURVATURES_H

// Fork of CGAL 6.1.x Polygon_mesh_processing/interpolated_corrected_curvatures.h
// for local experimentation. Original copyright GeometryFactory / CGAL.
// Renamed API: custom_interpolated_corrected_curvatures,
// Custom_principal_curvatures_and_directions (see namespace vespa_shyx).


#include <CGAL/assertions.h>
#include <CGAL/Polygon_mesh_processing/compute_normal.h>
#include <CGAL/Polygon_mesh_processing/measure.h>
#include <CGAL/Named_function_parameters.h>
#include <CGAL/property_map.h>
#include <CGAL/boost/graph/named_params_helper.h>
#include <CGAL/boost/graph/helpers.h>
#include <CGAL/boost/graph/iterator.h>
#include <CGAL/number_utils.h>
#include <Eigen/Eigenvalues>

#include "vtkCGALHelper.h"
#include "vtkSHYXRemeshExecution.h"

#include <numeric>
#include <cstdint>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace vespa_shyx {

using CGAL::Polygon_mesh_processing::average_edge_length;
using CGAL::Polygon_mesh_processing::compute_vertex_normals;
using CGAL::faces;
using CGAL::faces_around_face;
using CGAL::faces_around_target;
using CGAL::halfedge;
using CGAL::is_negative;
using CGAL::is_zero;
using CGAL::vertices;
using CGAL::vertices_around_face;

/** Populated by PrepareIccVertexNormalsForAdaptiveSizing when the feature mask is on:
 *  `v:vespa_icc_n_mask`, `v:vespa_icc_n_nonmask`, `f:vespa_icc_in_mask`.
 *  When active, per-**vertex** ICC aggregates sum only **non-mask** incident faces (ball expansion
 *  still traverses mask faces without adding their measures). Principal-direction extraction uses
 *  `vn_nonmask` as the reference normal. */
struct VespaIccDualNormalBundle
{
  bool active = false;
  CGAL_Surface::Property_map<CGAL_Surface::Vertex_index, CGAL_Kernel::Vector_3> vn_mask;
  CGAL_Surface::Property_map<CGAL_Surface::Vertex_index, CGAL_Kernel::Vector_3> vn_nonmask;
  CGAL_Surface::Property_map<CGAL_Surface::Face_index, bool> face_in_mask;
};

inline bool VespaIccTryLoadDualNormalBundle(const CGAL_Surface* host, VespaIccDualNormalBundle& out)
{
  out.active = false;
  if (host == nullptr)
  {
    return false;
  }
  const auto om =
    host->property_map<CGAL_Surface::Vertex_index, CGAL_Kernel::Vector_3>("v:vespa_icc_n_mask");
  const auto on =
    host->property_map<CGAL_Surface::Vertex_index, CGAL_Kernel::Vector_3>("v:vespa_icc_n_nonmask");
  const auto of = host->property_map<CGAL_Surface::Face_index, bool>("f:vespa_icc_in_mask");
  if (!om.has_value() || !on.has_value() || !of.has_value())
  {
    return false;
  }
  out.vn_mask      = *om;
  out.vn_nonmask   = *on;
  out.face_in_mask = *of;
  out.active       = true;
  return true;
}

template <typename Vertex_normal_map, typename face_descriptor, typename vertex_descriptor>
inline CGAL_Kernel::Vector_3 VespaIccCornerNormalForFace(const VespaIccDualNormalBundle* dual,
  Vertex_normal_map vnm, face_descriptor f, vertex_descriptor v)
{
  if (dual == nullptr || !dual->active)
  {
    return get(vnm, v);
  }
  const bool fm = get(dual->face_in_mask, f);
  return get(fm ? dual->vn_mask : dual->vn_nonmask, v);
}

/** True when @a f should not contribute to per-vertex ICC aggregates (dual bundle: mask faces). */
template <typename face_descriptor>
inline bool VespaIccSkipMaskedFaceForVertexAggregate(const VespaIccDualNormalBundle* dual,
  face_descriptor f)
{
  return dual != nullptr && dual->active && get(dual->face_in_mask, f);
}

/** Normal used to constrain principal directions when vertex aggregates are restricted to non-mask faces. */
template <typename GT, typename Vertex_normal_map, typename vertex_descriptor>
inline typename GT::Vector_3 VespaIccVertexNormalForPrincipalSolve(const VespaIccDualNormalBundle* dual,
  Vertex_normal_map vnm,
  vertex_descriptor v)
{
  if (dual != nullptr && dual->active)
  {
    return get(dual->vn_nonmask, v);
  }
  return get(vnm, v);
}


/**
  * \ingroup PMP_corrected_curvatures_grp
  *
  * \brief a struct for storing principal curvatures and directions.
  *
  * @tparam GT is the geometric traits class, model of `Kernel`.
*/
template<typename GT>
struct Custom_principal_curvatures_and_directions {

  /// min curvature magnitude
  typename GT::FT min_curvature;

  /// max curvature magnitude
  typename GT::FT max_curvature;

  /// min curvature direction vector
  typename GT::Vector_3 min_direction;

  /// max curvature direction vector
  typename GT::Vector_3 max_direction;

  Custom_principal_curvatures_and_directions() {
    min_curvature = 0;
    max_curvature = 0;
    min_direction = typename GT::Vector_3(0, 0, 0);
    max_direction = typename GT::Vector_3(0, 0, 0);
  }

  Custom_principal_curvatures_and_directions(
    typename GT::FT min_curvature,
    typename GT::FT max_curvature,
    typename GT::Vector_3 min_direction,
    typename GT::Vector_3 max_direction
  ) {
    this->min_curvature = min_curvature;
    this->max_curvature = max_curvature;
    this->min_direction = min_direction;
    this->max_direction = max_direction;
  }
};

namespace internal {

template<typename GT>
struct Vertex_measures {
  typename GT::FT area_measure = 0;
  typename GT::FT mean_curvature_measure = 0;
  typename GT::FT gaussian_curvature_measure = 0;
  std::array<typename GT::FT, 3 * 3> anisotropic_measure = { 0, 0, 0,
                                                             0, 0, 0,
                                                             0, 0, 0 };
};

template<typename GT>
typename GT::FT interpolated_corrected_area_measure_face(const std::vector<typename GT::Vector_3>& u,
  const std::vector<typename GT::Vector_3>& x)
{
  const std::size_t n = x.size();
  CGAL_precondition(u.size() == n);
  CGAL_precondition(n >= 3);

  typename GT::Construct_cross_product_vector_3 cross_product;

  // Triangle: use triangle formula
  if (n == 3)
  {
    const typename GT::Vector_3 um = (u[0] + u[1] + u[2]) / 3.0;
    return 0.5 * um * cross_product(x[1] - x[0], x[2] - x[0]);
  }
  // Quad: use the bilinear interpolation formula
  else if (n == 4)
  {
    // for the formulas below, values of verices 2 & 3 are swapped (compared to paper) to correct order.
    // the indices in paper vs in here are: 00 = 0, 10 = 1, 11 = 2, 01 = 3
    return (1.0 / 36.0) * (
      (4 * u[0] + 2 * u[1] + 2 * u[3] + u[2]) * cross_product(x[1] - x[0], x[3] - x[0])
      + (2 * u[0] + 4 * u[1] + u[3] + 2 * u[2]) * cross_product(x[1] - x[0], x[2] - x[1])
      + (2 * u[0] + u[1] + 4 * u[3] + 2 * u[2]) * cross_product(x[2] - x[3], x[3] - x[0])
      + (u[0] + 2 * u[1] + 2 * u[3] + 4 * u[2]) * cross_product(x[2] - x[3], x[2] - x[1])
      );
  }
  // N-gon: split into n triangles by polygon center and use triangle formula for each
  else
  {
    typename GT::FT mu0 = 0;

    // getting center of points
    typename GT::Vector_3 xc =
      std::accumulate(x.begin(), x.end(), typename GT::Vector_3(0, 0, 0));
    xc /= static_cast<typename GT::FT>(n);

    // getting unit average normal of points
    typename GT::Vector_3 uc =
      std::accumulate(u.begin(), u.end(), typename GT::Vector_3(0, 0, 0));
    uc /= sqrt(uc * uc);

    // summing each triangle's measure after triangulation by barycenter split.
    for (std::size_t i = 0; i < n; i++)
    {
      mu0 += interpolated_corrected_area_measure_face<GT>(
        std::vector<typename GT::Vector_3> {u[i], u[(i + 1) % n], uc},
        std::vector<typename GT::Vector_3> {x[i], x[(i + 1) % n], xc}
      );
    }
    return mu0;
  }
}

template<typename GT>
typename GT::FT interpolated_corrected_mean_curvature_measure_face(const std::vector<typename GT::Vector_3>& u,
  const std::vector<typename GT::Vector_3>& x)
{
  const std::size_t n = x.size();
  CGAL_precondition(u.size() == n);
  CGAL_precondition(n >= 3);

  typename GT::Construct_cross_product_vector_3 cross_product;

  // Triangle: use triangle formula
  if (n == 3)
  {
    const typename GT::Vector_3 um = (u[0] + u[1] + u[2]) / 3.0;

    return 0.5 * um * (cross_product(u[2] - u[1], x[0])
      + cross_product(u[0] - u[2], x[1])
      + cross_product(u[1] - u[0], x[2]));
  }
  // Quad: use the bilinear interpolation formula
  else if (n == 4)
  {
    // for the formulas below, values of verices 2 & 3 are swapped (compared to paper) to correct order.
    // the indices in paper vs in here are: 00 = 0, 10 = 1, 11 = 2, 01 = 3

    const typename GT::Vector_3 u02 = u[2] - u[0];
    const typename GT::Vector_3 u13 = u[3] - u[1];
    const typename GT::Vector_3 x0_cross = cross_product(u13, x[0]);
    const typename GT::Vector_3 x1_cross = -cross_product(u02, x[1]);
    const typename GT::Vector_3 x3_cross = cross_product(u02, x[3]);
    const typename GT::Vector_3 x2_cross = -cross_product(u13, x[2]);

    return (1.0 / 12.0) * (
      u[0] * (2 * x0_cross - cross_product((u[3] + u[2]), x[1]) + cross_product((u[1] + u[2]), x[3]) + x2_cross)
      + u[1] * (cross_product((u[3] + u[2]), x[0]) + 2 * x1_cross + x3_cross - cross_product((u[0] + u[3]), x[2]))
      + u[3] * (-cross_product((u[1] + u[2]), x[0]) + x1_cross + 2 * x3_cross + cross_product((u[0] + u[1]), x[2]))
      + u[2] * (x0_cross + cross_product((u[0] + u[3]), x[1]) - cross_product((u[0] + u[1]), x[3]) + 2 * x2_cross)
      );
  }
  // N-gon: split into n triangles by polygon center and use triangle formula for each
  else
  {
    typename GT::FT mu1 = 0;

    // getting center of points
    typename GT::Vector_3 xc =
      std::accumulate(x.begin(), x.end(), typename GT::Vector_3(0, 0, 0));
    xc /= static_cast<typename GT::FT>(n);

    // getting unit average normal of points
    typename GT::Vector_3 uc =
      std::accumulate(u.begin(), u.end(), typename GT::Vector_3(0, 0, 0));
    uc /= sqrt(uc * uc);

    // summing each triangle's measure after triangulation by barycenter split.
    for (std::size_t i = 0; i < n; i++)
    {
      mu1 += interpolated_corrected_mean_curvature_measure_face<GT>(
        std::vector<typename GT::Vector_3> {u[i], u[(i + 1) % n], uc},
        std::vector<typename GT::Vector_3> {x[i], x[(i + 1) % n], xc}
      );
    }
    return mu1;
  }
}

template<typename GT>
typename GT::FT interpolated_corrected_Gaussian_curvature_measure_face(const std::vector<typename GT::Vector_3>& u)
{
  const std::size_t n = u.size();
  CGAL_precondition(n >= 3);

  typename GT::Construct_cross_product_vector_3 cross_product;

  // Triangle: use triangle formula
  if (n == 3)
  {
    return 0.5 * u[0] * cross_product(u[1], u[2]);
  }
  // Quad: use the bilinear interpolation formula
  else if (n == 4)
  {
    // for the formulas below, values of verices 2 & 3 are swapped (compared to paper) to correct order.
    // the indices in paper vs in here are: 00 = 0, 10 = 1, 11 = 2, 01 = 3
    return (1.0 / 36.0) * (
      (4 * u[0] + 2 * u[1] + 2 * u[3] + u[2]) * cross_product(u[1] - u[0], u[3] - u[0])
      + (2 * u[0] + 4 * u[1] + u[3] + 2 * u[2]) * cross_product(u[1] - u[0], u[2] - u[1])
      + (2 * u[0] + u[1] + 4 * u[3] + 2 * u[2]) * cross_product(u[2] - u[3], u[3] - u[0])
      + (u[0] + 2 * u[1] + 2 * u[3] + 4 * u[2]) * cross_product(u[2] - u[3], u[2] - u[1])
      );
  }
  // N-gon: split into n triangles by polygon center and use triangle formula for each
  else
  {
    typename GT::FT mu2 = 0;

    // getting unit average normal of points
    typename GT::Vector_3 uc =
      std::accumulate(u.begin(), u.end(), typename GT::Vector_3(0, 0, 0));
    uc /= sqrt(uc * uc);

    // summing each triangle's measure after triangulation by barycenter split.
    for (std::size_t i = 0; i < n; i++)
    {
      mu2 += interpolated_corrected_Gaussian_curvature_measure_face<GT>(
        std::vector<typename GT::Vector_3> {u[i], u[(i + 1) % n], uc}
      );
    }
    return mu2;
  }
}

template<typename GT>
std::array<typename GT::FT, 3 * 3> interpolated_corrected_anisotropic_measure_face(const std::vector<typename GT::Vector_3>& u,
  const std::vector<typename GT::Vector_3>& x)
{
  const std::size_t n = x.size();
  CGAL_precondition(u.size() == n);
  CGAL_precondition(n >= 3);

  typename GT::Construct_cross_product_vector_3 cross_product;
  std::array<typename GT::FT, 3 * 3> muXY{ 0 };

  // Triangle: use triangle formula
  if (n == 3)
  {
    const typename GT::Vector_3 u01 = u[1] - u[0];
    const typename GT::Vector_3 u02 = u[2] - u[0];
    const typename GT::Vector_3 x01 = x[1] - x[0];
    const typename GT::Vector_3 x02 = x[2] - x[0];
    const typename GT::Vector_3 um = (u[0] + u[1] + u[2]) / 3.0;

    for (unsigned int ix = 0; ix < 3; ix++)
    {
      typename GT::Vector_3 X;
      if (ix == 0)
        X = typename GT::Vector_3(1, 0, 0);
      if (ix == 1)
        X = typename GT::Vector_3(0, 1, 0);
      if (ix == 2)
        X = typename GT::Vector_3(0, 0, 1);

      for (unsigned int iy = 0; iy < 3; iy++)
        muXY[ix * 3 + iy] = 0.5 * um * (cross_product(u02[iy] * X, x01) - cross_product(u01[iy] * X, x02));
    }
  }
  // Quad: use the bilinear interpolation formula
  else if (n == 4)
  {
    // for the formulas below, values of verices 2 & 3 are swapped (compared to paper) to correct order.
    // the indices in paper vs in here are: 00 = 0, 10 = 1, 11 = 2, 01 = 3
    for (unsigned int ix = 0; ix < 3; ix++)
    {
      typename GT::Vector_3 X;
      if (ix == 0)
        X = typename GT::Vector_3(1, 0, 0);
      if (ix == 1)
        X = typename GT::Vector_3(0, 1, 0);
      if (ix == 2)
        X = typename GT::Vector_3(0, 0, 1);

      const typename GT::Vector_3 u0xX = cross_product(u[0], X);
      const typename GT::Vector_3 u1xX = cross_product(u[1], X);
      const typename GT::Vector_3 u2xX = cross_product(u[2], X);
      const typename GT::Vector_3 u3xX = cross_product(u[3], X);

      for (unsigned int iy = 0; iy < 3; iy++)
        muXY[ix * 3 + iy] = (1.0 / 72.0) * (

          u[0][iy] * (u0xX * (-x[0] - 11 * x[1] + 13 * x[3] - x[2])
            + u1xX * (-5 * x[0] - 7 * x[1] + 11 * x[3] + x[2])
            + u3xX * (x[0] - 7 * x[1] + 11 * x[3] - 5 * x[2])
            + u2xX * (-x[0] - 5 * x[1] + 7 * x[3] - x[2])
            )
          + u[1][iy] * (u0xX * (13 * x[0] - x[1] - 7 * x[3] - 5 * x[2])
            + u1xX * (17 * x[0] - 5 * x[1] - 5 * x[3] - 7 * x[2])
            + u3xX * (5 * x[0] + x[1] + x[3] - 7 * x[2])
            + u2xX * (7 * x[0] - x[1] + 5 * x[3] - 11 * x[2])
            )
          + u[2][iy] * (u0xX * (-11 * x[0] + 5 * x[1] - x[3] + 7 * x[2])
            + u1xX * (-7 * x[0] + x[1] + x[3] + 5 * x[2])
            + u3xX * (-7 * x[0] - 5 * x[1] - 5 * x[3] + 17 * x[2])
            + u2xX * (-5 * x[0] - 7 * x[1] - x[3] + 13 * x[2])
            )
          + u[3][iy] * (u0xX * (-x[0] + 7 * x[1] - 5 * x[3] - x[2])
            + u1xX * (-5 * x[0] + 11 * x[1] - 7 * x[3] + x[2])
            + u3xX * (x[0] + 11 * x[1] - 7 * x[3] - 5 * x[2])
            + u2xX * (-x[0] + 13 * x[1] - 11 * x[3] - x[2])
            )

          );
    }
  }
  // N-gon: split into n triangles by polygon center and use triangle formula for each
  else
  {
    // getting center of points
    typename GT::Vector_3 xc =
      std::accumulate(x.begin(), x.end(), typename GT::Vector_3(0, 0, 0));
    xc /= static_cast<typename GT::FT>(n);

    // getting unit average normal of points
    typename GT::Vector_3 uc =
      std::accumulate(u.begin(), u.end(), typename GT::Vector_3(0, 0, 0));
    uc /= sqrt(uc * uc);

    // summing each triangle's measure after triangulation by barycenter split.
    for (std::size_t i = 0; i < n; i++)
    {
      std::array<typename GT::FT, 3 * 3> muXY_curr_triangle =
        interpolated_corrected_anisotropic_measure_face<GT>(
          std::vector<typename GT::Vector_3> {u[i], u[(i + 1) % n], uc},
          std::vector<typename GT::Vector_3> {x[i], x[(i + 1) % n], xc}
      );

      for (std::size_t ix = 0; ix < 3; ix++)
        for (std::size_t iy = 0; iy < 3; iy++)
          muXY[ix * 3 + iy] += muXY_curr_triangle[ix * 3 + iy];
    }
  }
  return muXY;
}

template<typename GT>
typename GT::FT face_in_ball_ratio(const std::vector<typename GT::Vector_3>& x,
  const typename GT::FT r,
  const typename GT::Vector_3 c)
{
  const std::size_t n = x.size();

  // getting center of points
  typename GT::Vector_3 xm =
    std::accumulate(x.begin(), x.end(), typename GT::Vector_3(0, 0, 0));
  xm /= static_cast<typename GT::FT>(n);

  // computing squared distance of furthest and closest point to ball center
  typename GT::FT d_min = (xm - c).squared_length();
  typename GT::FT d_max = d_min;

  for (const typename GT::Vector_3 xi : x)
  {
    const typename GT::FT d_sq = (xi - c).squared_length();
    d_max = (std::max)(d_sq, d_max);
    d_min = (std::min)(d_sq, d_min);
  }

  // if the furthest point is inside ball, return 1
  if (d_max <= r * r) return 1.0;
  // if the closest point is outside ball, return 0
  else if (r * r <= d_min) return 0.0;

  // else, approximate inclusion ratio of the triangle:
  d_max = sqrt(d_max);
  d_min = sqrt(d_min);
  return (r - d_min) / (d_max - d_min);
}

template<typename GT>
Custom_principal_curvatures_and_directions<GT> principal_curvatures_and_directions_from_anisotropic_measures(
  const std::array<typename GT::FT, 3 * 3> anisotropic_measure,
  const typename GT::FT v_mu0,
  const typename GT::Vector_3 u_GT,
  const typename GT::FT avg_edge_length
)
{
  // putting anisotropic measure in matrix form
  Eigen::Matrix<typename GT::FT, 3, 3> v_muXY = Eigen::Matrix<typename GT::FT, 3, 3>::Zero();

  for (std::size_t ix = 0; ix < 3; ix++)
    for (std::size_t iy = 0; iy < 3; iy++)
      v_muXY(ix, iy) = anisotropic_measure[ix * 3 + iy];

  // constant factor K to force the principal direction eigenvectors to be tangential to the surface
  Eigen::Matrix<typename GT::FT, 3, 1> u(u_GT.x(), u_GT.y(), u_GT.z());
  const typename GT::FT K = 1000 * avg_edge_length * v_mu0;

  // symmetrizing and adding the constant term
  v_muXY = 0.5 * (v_muXY + v_muXY.transpose()) + K * u * u.transpose();


  // computing eigenvalues and eigenvectors
  Eigen::SelfAdjointEigenSolver<Eigen::Matrix <typename GT::FT, 3, 3>> eigensolver;

  eigensolver.computeDirect(v_muXY);

  if (eigensolver.info() != Eigen::Success)
    return Custom_principal_curvatures_and_directions<GT>();

  const Eigen::Matrix<typename GT::FT, 3, 1> eig_vals = eigensolver.eigenvalues();
  const Eigen::Matrix<typename GT::FT, 3, 3> eig_vecs = eigensolver.eigenvectors();

  const typename GT::Vector_3 min_eig_vec(eig_vecs(0, 1), eig_vecs(1, 1), eig_vecs(2, 1));
  const typename GT::Vector_3 max_eig_vec(eig_vecs(0, 0), eig_vecs(1, 0), eig_vecs(2, 0));

  // returning principal curvatures and directions (with the correct sign)
  return Custom_principal_curvatures_and_directions<GT>(
    (!is_zero(v_mu0)) ? -eig_vals[1] / v_mu0 : 0.0,
    (!is_zero(v_mu0)) ? -eig_vals[0] / v_mu0 : 0.0,
    min_eig_vec,
    max_eig_vec
    );
}

// measures are computed for faces only if they are adjacent to the vertex
template<typename GT, typename PolygonMesh, typename VPM, typename VNM>
Vertex_measures<GT> interpolated_corrected_measures_one_vertex_no_radius(
  const PolygonMesh& pmesh,
  const typename boost::graph_traits<PolygonMesh>::vertex_descriptor v,
  const bool is_mean_curvature_selected,
  const bool is_Gaussian_curvature_selected,
  const bool is_principal_curvatures_and_directions_selected,
  const VPM vpm,
  const VNM vnm,
  const VespaIccDualNormalBundle* vespa_dual_bundle = nullptr
)
{
  typedef typename boost::graph_traits<PolygonMesh>::face_descriptor face_descriptor;
  typedef typename boost::graph_traits<PolygonMesh>::vertex_descriptor vertex_descriptor;
  typedef typename GT::Point_3 Point_3;
  typedef typename GT::Vector_3 Vector_3;
  typedef typename GT::FT FT;

  Vertex_measures<GT> vertex_measures;

  std::vector<Vector_3> x;
  std::vector<Vector_3> u;

  // compute for each face around the vertex (except the null (boundary) face)
  for (face_descriptor f : faces_around_target(halfedge(v, pmesh), pmesh)) {
    if (f != boost::graph_traits<PolygonMesh>::null_face())
    {
      if (VespaIccSkipMaskedFaceForVertexAggregate(vespa_dual_bundle, f))
      {
        continue;
      }
      // looping over vertices in face to get point coordinates and normal vectors
      for (vertex_descriptor vi : vertices_around_face(halfedge(f, pmesh), pmesh))
      {
        const Point_3& pi = get(vpm, vi);
        const Vector_3 ui = VespaIccCornerNormalForFace(vespa_dual_bundle, vnm, f, vi);
        x.push_back(Vector_3(pi.x(), pi.y(), pi.z()));
        u.push_back(ui);
      }

      // compute measures for selected curvatures (area is always computed)
      vertex_measures.area_measure += interpolated_corrected_area_measure_face<GT>(u, x);

      if (is_mean_curvature_selected)
        vertex_measures.mean_curvature_measure += interpolated_corrected_mean_curvature_measure_face<GT>(u, x);

      if (is_Gaussian_curvature_selected)
        vertex_measures.gaussian_curvature_measure += interpolated_corrected_Gaussian_curvature_measure_face<GT>(u);

      if (is_principal_curvatures_and_directions_selected)
      {
        const std::array<FT, 3 * 3> face_anisotropic_measure = interpolated_corrected_anisotropic_measure_face<GT>(u, x);
        for (std::size_t i = 0; i < 3 * 3; i++)
          vertex_measures.anisotropic_measure[i] += face_anisotropic_measure[i];
      }
    }

    x.clear();
    u.clear();
  }
  return vertex_measures;
}

// measures are computed for faces only if they are in the ball of radius 'radius' centered at the vertex
template<typename GT, typename PolygonMesh, typename VPM, typename VNM>
Vertex_measures<GT> interpolated_corrected_measures_one_vertex(
  const PolygonMesh& pmesh,
  const typename boost::graph_traits<PolygonMesh>::vertex_descriptor v,
  const typename GT::FT radius,
  const bool is_mean_curvature_selected,
  const bool is_Gaussian_curvature_selected,
  const bool is_principal_curvatures_and_directions_selected,
  const VPM vpm,
  const VNM vnm,
  const VespaIccDualNormalBundle* vespa_dual_bundle = nullptr
)
{
  typedef typename boost::graph_traits<PolygonMesh>::face_descriptor face_descriptor;
  typedef typename boost::graph_traits<PolygonMesh>::vertex_descriptor vertex_descriptor;
  typedef typename GT::Point_3 Point_3;
  typedef typename GT::Vector_3 Vector_3;
  typedef typename GT::FT FT;

  // the ball expansion is done using a BFS traversal from the vertex
  std::queue<face_descriptor> bfs_queue;
  std::unordered_set<face_descriptor> bfs_visited;

  Vertex_measures<GT> vertex_measures;

  const Point_3& vp = get(vpm, v);
  Vector_3 c(vp.x(), vp.y(), vp.z());

  for (face_descriptor f : faces_around_target(halfedge(v, pmesh), pmesh)) {
    if (f != boost::graph_traits<PolygonMesh>::null_face())
    {
      bfs_queue.push(f);
      bfs_visited.insert(f);
    }
  }
  std::vector<Vector_3> x;
  std::vector<Vector_3> u;
  while (!bfs_queue.empty()) {
    face_descriptor fi = bfs_queue.front();
    bfs_queue.pop();

    // looping over vertices in face to get point coordinates and normal vectors
    for (vertex_descriptor vi : vertices_around_face(halfedge(fi, pmesh), pmesh))
    {
      const Point_3& pi = get(vpm, vi);
      const Vector_3 ui = VespaIccCornerNormalForFace(vespa_dual_bundle, vnm, fi, vi);
      x.push_back(Vector_3(pi.x(), pi.y(), pi.z()));
      u.push_back(ui);
    }

    // approximate inclusion ratio of the face in the ball
    const FT f_ratio = face_in_ball_ratio<GT>(x, radius, c);

    // if it is not 0 (not completely outside), compute measures for selected curvatures (area is always computed)
    // and add neighboring faces to the bfs queue
    if (!is_zero(f_ratio))
    {
      if (!VespaIccSkipMaskedFaceForVertexAggregate(vespa_dual_bundle, fi))
      {
        vertex_measures.area_measure += f_ratio * interpolated_corrected_area_measure_face<GT>(u, x);

        if (is_mean_curvature_selected)
          vertex_measures.mean_curvature_measure += f_ratio * interpolated_corrected_mean_curvature_measure_face<GT>(u, x);

        if (is_Gaussian_curvature_selected)
          vertex_measures.gaussian_curvature_measure += f_ratio * interpolated_corrected_Gaussian_curvature_measure_face<GT>(u);

        if (is_principal_curvatures_and_directions_selected)
        {
          const std::array<FT, 3 * 3> face_anisotropic_measure = interpolated_corrected_anisotropic_measure_face<GT>(u, x);
          for (std::size_t i = 0; i < 3 * 3; i++)
            vertex_measures.anisotropic_measure[i] += f_ratio * face_anisotropic_measure[i];
        }
      }

      for (face_descriptor fj : faces_around_face(halfedge(fi, pmesh), pmesh))
      {
        if (bfs_visited.find(fj) == bfs_visited.end() && fj != boost::graph_traits<PolygonMesh>::null_face())
        {
          bfs_queue.push(fj);
          bfs_visited.insert(fj);
        }
      }
    }

    x.clear();
    u.clear();
  }
  return vertex_measures;
}

template <class T>
void set_value(const T& value, std::reference_wrapper<T> rw)
{
  rw.get()=value;
}

template <class T>
void set_value(const T&, CGAL::internal_np::Param_not_found)
{}

// computes selected curvatures for one specific vertex
template<typename PolygonMesh,
         typename NamedParameters>
void custom_interpolated_corrected_curvatures_one_vertex(
  const PolygonMesh& pmesh,
  const typename boost::graph_traits<PolygonMesh>::vertex_descriptor v,
  const NamedParameters& np,
  const CGAL_Surface* vespa_dual_normal_property_host = nullptr)
{
  typedef typename CGAL::GetGeomTraits<PolygonMesh, NamedParameters>::type GT;
  typedef typename CGAL::GetVertexPointMap<PolygonMesh, NamedParameters>::const_type Vertex_position_map;

  typedef CGAL::dynamic_vertex_property_t<typename GT::Vector_3> Vector_map_tag;
  typedef typename boost::property_map<PolygonMesh, Vector_map_tag>::const_type Default_vector_map;
  typedef typename CGAL::internal_np::Lookup_named_param_def<CGAL::internal_np::vertex_normal_map_t,
    NamedParameters,
    Default_vector_map>::type Vertex_normal_map;

  using CGAL::Polygon_mesh_processing::parameters::choose_parameter;
  using CGAL::Polygon_mesh_processing::parameters::get_parameter;
  using CGAL::Polygon_mesh_processing::parameters::is_default_parameter;

  VespaIccDualNormalBundle dual_storage;
  const VespaIccDualNormalBundle* dual_ptr = nullptr;
  if (vespa_dual_normal_property_host != nullptr &&
    VespaIccTryLoadDualNormalBundle(vespa_dual_normal_property_host, dual_storage))
  {
    dual_ptr = &dual_storage;
  }

  Vertex_position_map vpm = choose_parameter(get_parameter(np, CGAL::internal_np::vertex_point),
    CGAL::get_const_property_map(CGAL::vertex_point, pmesh));

  Vertex_normal_map vnm = choose_parameter(get_parameter(np, CGAL::internal_np::vertex_normal_map),
    get(Vector_map_tag(), pmesh));

  // if the normal map is not provided, compute it
  if (is_default_parameter<NamedParameters, CGAL::internal_np::vertex_normal_map_t>::value)
    compute_vertex_normals(pmesh, vnm, np);

  // if no radius is given, we pass -1 which will make the expansion be only on the incident faces instead of a ball
  typename GT::FT radius = choose_parameter(get_parameter(np, CGAL::internal_np::ball_radius), -1);

  // calculate avg_edge_length as it is used in case radius is 0, and in the principal curvature computation later
  typename GT::FT avg_edge_length = average_edge_length<PolygonMesh>(pmesh);

  // if the radius is 0, we use a small epsilon to expand the ball (scaled with the average edge length)
  if (is_zero(radius))
    radius = avg_edge_length * 1e-6;

  // determine which curvatures are selected
  const bool is_mean_curvature_selected = !is_default_parameter<NamedParameters, CGAL::internal_np::vertex_mean_curvature_t>::value;
  const bool is_Gaussian_curvature_selected = !is_default_parameter<NamedParameters, CGAL::internal_np::vertex_Gaussian_curvature_t>::value;
  const bool is_principal_curvatures_and_directions_selected = !is_default_parameter<NamedParameters, CGAL::internal_np::vertex_principal_curvatures_and_directions_t>::value;

  Vertex_measures<GT> vertex_measures;

  // if the radius is negative, we do not expand the ball (only the incident faces)
  if (is_negative(radius))
  {
    vertex_measures = interpolated_corrected_measures_one_vertex_no_radius<GT>(
      pmesh,
      v,
      is_mean_curvature_selected,
      is_Gaussian_curvature_selected,
      is_principal_curvatures_and_directions_selected,
      vpm,
      vnm,
      dual_ptr
      );
  }
  else
  {
    vertex_measures = interpolated_corrected_measures_one_vertex<GT>(
      pmesh,
      v,
      radius,
      is_mean_curvature_selected,
      is_Gaussian_curvature_selected,
      is_principal_curvatures_and_directions_selected,
      vpm,
      vnm,
      dual_ptr
      );
  }

  // compute the selected curvatures from expanded measures
  if (is_mean_curvature_selected) {
    set_value(!is_zero(vertex_measures.area_measure) ? 0.5 * vertex_measures.mean_curvature_measure / vertex_measures.area_measure : 0,
              get_parameter(np, CGAL::internal_np::vertex_mean_curvature));
  }

  if (is_Gaussian_curvature_selected) {
    set_value(!is_zero(vertex_measures.area_measure) ? vertex_measures.gaussian_curvature_measure / vertex_measures.area_measure : 0,
              get_parameter(np, CGAL::internal_np::vertex_Gaussian_curvature));
  }

  if (is_principal_curvatures_and_directions_selected) {
    // compute the principal curvatures and directions from the anisotropic measures
    const typename GT::Vector_3 v_normal = VespaIccVertexNormalForPrincipalSolve<GT>(dual_ptr, vnm, v);
    const Custom_principal_curvatures_and_directions<GT> principal_curvatures_and_directions = principal_curvatures_and_directions_from_anisotropic_measures<GT>(
      vertex_measures.anisotropic_measure,
      vertex_measures.area_measure,
      v_normal,
      avg_edge_length
      );
    set_value(principal_curvatures_and_directions, get_parameter(np, CGAL::internal_np::vertex_principal_curvatures_and_directions));
  }
}


template<typename PolygonMesh, class NamedParameters>
class Custom_interpolated_corrected_curvatures_computer
{
  typedef typename CGAL::GetGeomTraits<PolygonMesh, NamedParameters>::type GT;

  typedef typename GT::FT FT;
  typedef typename GT::Point_3 Point_3;
  typedef typename GT::Vector_3 Vector_3;

  typedef typename boost::graph_traits<PolygonMesh>::halfedge_descriptor Halfedge_descriptor;
  typedef typename boost::graph_traits<PolygonMesh>::edge_descriptor Edge_descriptor;
  typedef typename boost::graph_traits<PolygonMesh>::face_descriptor face_descriptor;
  typedef typename boost::graph_traits<PolygonMesh>::vertex_descriptor vertex_descriptor;

  typedef typename CGAL::GetVertexPointMap<PolygonMesh, NamedParameters>::const_type Vertex_position_map;

  typedef CGAL::dynamic_vertex_property_t<Vector_3> Vector_map_tag;
  typedef typename boost::property_map<PolygonMesh, Vector_map_tag>::const_type Default_vector_map;
  typedef typename CGAL::internal_np::Lookup_named_param_def<CGAL::internal_np::vertex_normal_map_t,
    NamedParameters,
    Default_vector_map>::type Vertex_normal_map;

  typedef CGAL::Constant_property_map<vertex_descriptor, FT> Default_scalar_map;
  typedef typename CGAL::internal_np::Lookup_named_param_def<CGAL::internal_np::vertex_mean_curvature_map_t,
    NamedParameters,
    Default_scalar_map>::type Vertex_mean_curvature_map;

  typedef typename CGAL::internal_np::Lookup_named_param_def<CGAL::internal_np::vertex_Gaussian_curvature_map_t,
    NamedParameters,
    Default_scalar_map>::type Vertex_Gaussian_curvature_map;

  typedef CGAL::Constant_property_map<vertex_descriptor, Custom_principal_curvatures_and_directions<GT>> Default_principal_map;
  typedef typename CGAL::internal_np::Lookup_named_param_def<CGAL::internal_np::vertex_principal_curvatures_and_directions_map_t,
    NamedParameters,
    Default_principal_map>::type Vertex_principal_curvatures_and_directions_map;

  using FaceMeasureTag = CGAL::dynamic_face_property_t<Vertex_measures<GT>>;
  using FaceMeasureMap = typename boost::property_map<PolygonMesh, FaceMeasureTag>::const_type;

private:
  const PolygonMesh& pmesh;
  const CGAL_Surface* vespa_dual_prop_host_;
  VespaIccDualNormalBundle vespa_dual_bundle_;
  Vertex_position_map vpm;
  Vertex_normal_map vnm;
  FT ball_radius;
  FT avg_edge_length;
  int neighborhood_rings;

  bool is_mean_curvature_selected;
  bool is_Gaussian_curvature_selected;
  bool is_principal_curvatures_and_directions_selected;

  Vertex_mean_curvature_map mean_curvature_map;
  Vertex_Gaussian_curvature_map gaussian_curvature_map;
  Vertex_principal_curvatures_and_directions_map principal_curvatures_and_directions_map;

  FaceMeasureMap face_measures;
  std::unordered_map<face_descriptor, Vertex_measures<GT>> local_face_measures;
  bool measure_faces_on_demand = false;
  std::vector<Vector_3> face_points;
  std::vector<Vector_3> face_normals;
  std::vector<Vector_3> ball_points;
  std::vector<std::pair<face_descriptor, int>> neighborhood_queue;
  using VisitMap = typename boost::property_map<PolygonMesh,
    CGAL::dynamic_face_property_t<std::uint32_t>>::const_type;
  VisitMap neighborhood_visits;
  std::uint32_t neighborhood_stamp = 0;

  void begin_neighborhood()
  {
    neighborhood_queue.clear();
    if (++neighborhood_stamp == 0 || neighborhood_stamp == 1)
    {
      neighborhood_visits = get(CGAL::dynamic_face_property_t<std::uint32_t>(), pmesh);
      neighborhood_stamp = 1;
    }
  }

  bool visit_face(face_descriptor f, int hop)
  {
    if (f == boost::graph_traits<PolygonMesh>::null_face() ||
        get(neighborhood_visits, f) == neighborhood_stamp)
      return false;
    put(neighborhood_visits, f, neighborhood_stamp);
    neighborhood_queue.emplace_back(f, hop);
    return true;
  }

  void set_named_params(const NamedParameters& np)
  {
    using CGAL::Polygon_mesh_processing::parameters::choose_parameter;
    using CGAL::Polygon_mesh_processing::parameters::get_parameter;
    using CGAL::Polygon_mesh_processing::parameters::is_default_parameter;

    vpm = choose_parameter(get_parameter(np, CGAL::internal_np::vertex_point),
      CGAL::get_const_property_map(CGAL::vertex_point, pmesh));

    vnm = choose_parameter(get_parameter(np, CGAL::internal_np::vertex_normal_map),
      get(Vector_map_tag(), pmesh));

    // if no normal map is given, compute normals
    if (is_default_parameter<NamedParameters, CGAL::internal_np::vertex_normal_map_t>::value)
      compute_vertex_normals(pmesh, vnm, np);

    // if no radius is given, we pass -1 which will make the expansion be only on the incident faces instead of a ball
    const FT radius = choose_parameter(get_parameter(np, CGAL::internal_np::ball_radius), -1);
    avg_edge_length = average_edge_length<PolygonMesh>(pmesh);
    set_ball_radius(radius);

    // check which curvature maps are provided by the user (determines which curvatures are computed)
    is_mean_curvature_selected = !is_default_parameter<NamedParameters, CGAL::internal_np::vertex_mean_curvature_map_t>::value;
    is_Gaussian_curvature_selected = !is_default_parameter<NamedParameters, CGAL::internal_np::vertex_Gaussian_curvature_map_t>::value;
    is_principal_curvatures_and_directions_selected = !is_default_parameter<NamedParameters, CGAL::internal_np::vertex_principal_curvatures_and_directions_map_t>::value;

    mean_curvature_map = choose_parameter(get_parameter(np, CGAL::internal_np::vertex_mean_curvature_map), Default_scalar_map());
    gaussian_curvature_map = choose_parameter(get_parameter(np, CGAL::internal_np::vertex_Gaussian_curvature_map), Default_scalar_map());
    principal_curvatures_and_directions_map = choose_parameter(get_parameter(np, CGAL::internal_np::vertex_principal_curvatures_and_directions_map), Default_principal_map());
  }

  void set_ball_radius(const FT radius) {
    // if given radius is 0, we use a small epsilon to expand the ball (scaled by the average edge length)
    if (is_zero(radius))
      ball_radius = avg_edge_length * 1e-6;
    else
      ball_radius = radius;
  }

public:

  Custom_interpolated_corrected_curvatures_computer(const PolygonMesh& pmesh, const NamedParameters& np,
    const CGAL_Surface* vespa_dual_prop_host = nullptr, int neighborhood_rings_in = 0,
    const std::vector<vertex_descriptor>* target_vertices = nullptr)
    : pmesh(pmesh)
    , vespa_dual_prop_host_(vespa_dual_prop_host)
    , neighborhood_rings(neighborhood_rings_in > 0 ? neighborhood_rings_in : 0)
  {
    vespa_dual_bundle_.active = false;
    if (vespa_dual_prop_host_ != nullptr)
    {
      VespaIccTryLoadDualNormalBundle(vespa_dual_prop_host_, vespa_dual_bundle_);
    }
    set_named_params(np);
    // k-ring aggregation ignores Euclidean ball_radius.
    if (neighborhood_rings >= 1)
    {
      ball_radius = -1;
    }

    if (is_mean_curvature_selected || is_Gaussian_curvature_selected || is_principal_curvatures_and_directions_selected)
    {
      face_points.reserve(3);
      face_normals.reserve(3);

      measure_faces_on_demand = target_vertices != nullptr;
      if (target_vertices)
        compute_selected_curvatures(*target_vertices);
      else
      {
        face_measures = get(FaceMeasureTag(), pmesh);
        std::vector<face_descriptor> face_list;
        for (face_descriptor f : faces(pmesh))
          face_list.push_back(f);
        vespa_shyx_air_remesh_internals::RemeshFor(
          static_cast<vtkIdType>(face_list.size()), [&](vtkIdType begin, vtkIdType end) {
            auto worker = *this;
            worker.face_points.reserve(3);
            worker.face_normals.reserve(3);
            for (vtkIdType i = begin; i < end; ++i)
              put(face_measures, face_list[i], worker.compute_face_measures(face_list[i]));
          });
        compute_selected_curvatures(vertices(pmesh));
      }
    }
  }

private:

  Vertex_measures<GT> compute_face_measures(face_descriptor f)
  {
    face_points.clear();
    face_normals.clear();
    const VespaIccDualNormalBundle* corners_dual =
      vespa_dual_bundle_.active ? &vespa_dual_bundle_ : nullptr;

    for (vertex_descriptor v : vertices_around_face(halfedge(f, pmesh), pmesh))
    {
      const Point_3& p = get(vpm, v);
      face_points.push_back(Vector_3(p.x(), p.y(), p.z()));
      face_normals.push_back(VespaIccCornerNormalForFace(corners_dual, vnm, f, v));
    }
    Vertex_measures<GT> measures;
    measures.area_measure = interpolated_corrected_area_measure_face<GT>(face_normals, face_points);
    if (is_mean_curvature_selected)
      measures.mean_curvature_measure =
        interpolated_corrected_mean_curvature_measure_face<GT>(face_normals, face_points);
    if (is_Gaussian_curvature_selected)
      measures.gaussian_curvature_measure =
        interpolated_corrected_Gaussian_curvature_measure_face<GT>(face_normals);
    if (is_principal_curvatures_and_directions_selected)
      measures.anisotropic_measure =
        interpolated_corrected_anisotropic_measure_face<GT>(face_normals, face_points);
    return measures;
  }

  // expand the measures of the faces incident to v
  Vertex_measures<GT> expand_interpolated_corrected_measure_vertex_no_radius(vertex_descriptor v)
  {
    Vertex_measures<GT> vertex_measures;

    const VespaIccDualNormalBundle* dual_corner =
      vespa_dual_bundle_.active ? &vespa_dual_bundle_ : nullptr;

    // add the measures of the faces incident to v (excluding the null (boundary) face)
    for (face_descriptor f : faces_around_target(halfedge(v, pmesh), pmesh)) {
      if (f == boost::graph_traits<PolygonMesh>::null_face())
        continue;

      if (VespaIccSkipMaskedFaceForVertexAggregate(dual_corner, f))
        continue;

      accumulate_face_measures(vertex_measures, f);
    }

    return vertex_measures;
  }

  void accumulate_face_measures(Vertex_measures<GT>& vertex_measures, face_descriptor f,
    FT weight = FT(1))
  {
    const auto& measures = this->get_face_measures(f);
    vertex_measures.area_measure += weight * measures.area_measure;
    if (is_mean_curvature_selected)
      vertex_measures.mean_curvature_measure += weight * measures.mean_curvature_measure;
    if (is_Gaussian_curvature_selected)
      vertex_measures.gaussian_curvature_measure += weight * measures.gaussian_curvature_measure;
    if (is_principal_curvatures_and_directions_selected)
    {
      for (std::size_t i = 0; i < 3 * 3; i++)
        vertex_measures.anisotropic_measure[i] += weight * measures.anisotropic_measure[i];
    }
  }

  const Vertex_measures<GT>& get_face_measures(face_descriptor f)
  {
    if (!measure_faces_on_demand)
      return get(face_measures, f);

    auto [it, inserted] = local_face_measures.try_emplace(f);
    if (inserted)
      it->second = compute_face_measures(f);
    return it->second;
  }

  // Face-hop neighborhood: hop 1 = incident faces (same as no_radius). Hop k includes faces
  // reached by (k-1) dual-graph steps (faces_around_face). No Euclidean weighting.
  Vertex_measures<GT> expand_interpolated_corrected_measure_vertex_k_ring(vertex_descriptor v)
  {
    if (neighborhood_rings <= 1)
      return expand_interpolated_corrected_measure_vertex_no_radius(v);

    begin_neighborhood();
    Vertex_measures<GT> vertex_measures;

    const VespaIccDualNormalBundle* dual_corner =
      vespa_dual_bundle_.active ? &vespa_dual_bundle_ : nullptr;

    for (face_descriptor f : faces_around_target(halfedge(v, pmesh), pmesh))
    {
      if (f == boost::graph_traits<PolygonMesh>::null_face())
        continue;
      visit_face(f, 1);
    }

    for (std::size_t cursor = 0; cursor < neighborhood_queue.size(); ++cursor)
    {
      const face_descriptor fi = neighborhood_queue[cursor].first;
      const int hop = neighborhood_queue[cursor].second;

      if (!VespaIccSkipMaskedFaceForVertexAggregate(dual_corner, fi))
        accumulate_face_measures(vertex_measures, fi);

      if (hop >= neighborhood_rings)
        continue;

      for (face_descriptor fj : faces_around_face(halfedge(fi, pmesh), pmesh))
      {
        visit_face(fj, hop + 1);
      }
    }

    return vertex_measures;
  }

  // expand the measures of the faces inside the ball of radius r around v
  Vertex_measures<GT> expand_interpolated_corrected_measure_vertex(vertex_descriptor v)
  {
    // the ball expansion is done using a BFS traversal from the vertex
    begin_neighborhood();

    const Point_3& vp = get(vpm, v);
    const Vector_3& c = Vector_3(vp.x(), vp.y(), vp.z());

    Vertex_measures<GT> vertex_measures;

    const VespaIccDualNormalBundle* dual_corner =
      vespa_dual_bundle_.active ? &vespa_dual_bundle_ : nullptr;

    // add the measures of the faces incident to v (excluding the null (boundary) face)
    for (face_descriptor f : faces_around_target(halfedge(v, pmesh), pmesh)) {
      if (f != boost::graph_traits<PolygonMesh>::null_face())
      {
        visit_face(f, 1);
      }
    }
    for (std::size_t cursor = 0; cursor < neighborhood_queue.size(); ++cursor) {
      face_descriptor fi = neighborhood_queue[cursor].first;

      // looping over vertices in face to get point coordinates
      ball_points.clear();
      for (vertex_descriptor vi : vertices_around_face(halfedge(fi, pmesh), pmesh))
      {
        const Point_3& pi = get(vpm, vi);
        ball_points.push_back(Vector_3(pi.x(), pi.y(), pi.z()));
      }

      // compute the inclusion ratio of the face in the ball
      const FT f_ratio = face_in_ball_ratio<GT>(ball_points, ball_radius, c);

      // if the face is inside the ball, add the measures
      // only add the measures for the selected curvatures (area measure is always added)
      if (!is_zero(f_ratio))
      {
        if (!VespaIccSkipMaskedFaceForVertexAggregate(dual_corner, fi))
          accumulate_face_measures(vertex_measures, fi, f_ratio);

        for (face_descriptor fj : faces_around_face(halfedge(fi, pmesh), pmesh))
        {
          visit_face(fj, 1);
        }
      }
    }
    return vertex_measures;
  }

  struct CurvatureResult
  {
    FT mean = 0;
    FT gaussian = 0;
    Custom_principal_curvatures_and_directions<GT> principal;
  };

  CurvatureResult compute_curvature(vertex_descriptor v)
  {
    CurvatureResult result;
    // expand the computed measures (on faces) to the vertices
    Vertex_measures<GT> vertex_measures = (neighborhood_rings >= 1) ?
      expand_interpolated_corrected_measure_vertex_k_ring(v) :
      ((is_negative(ball_radius)) ?
        expand_interpolated_corrected_measure_vertex_no_radius(v) :
        expand_interpolated_corrected_measure_vertex(v));

    // compute the selected curvatures from the expanded measures and store them in the property maps
    // if the area measure is zero, the curvature is set to zero
    if (is_mean_curvature_selected) {
      result.mean = !is_zero(vertex_measures.area_measure) ?
        0.5 * vertex_measures.mean_curvature_measure / vertex_measures.area_measure : FT(0);
    }

    if (is_Gaussian_curvature_selected) {
      result.gaussian = !is_zero(vertex_measures.area_measure) ?
        vertex_measures.gaussian_curvature_measure / vertex_measures.area_measure : FT(0);
    }

    if (is_principal_curvatures_and_directions_selected) {
      // compute the principal curvatures and directions from the anisotropic measure
      const Vector_3 v_normal = VespaIccVertexNormalForPrincipalSolve<GT>(
        vespa_dual_bundle_.active ? &vespa_dual_bundle_ : nullptr, vnm, v);
      const Custom_principal_curvatures_and_directions<GT> principal_curvatures_and_directions = principal_curvatures_and_directions_from_anisotropic_measures<GT>(
        vertex_measures.anisotropic_measure,
        vertex_measures.area_measure,
        v_normal,
        avg_edge_length
        );
      result.principal = principal_curvatures_and_directions;
    }
    return result;
  }

  template <typename VertexRange>
  void compute_selected_curvatures(const VertexRange& target_vertices)
  {
    std::vector<vertex_descriptor> vertex_list;
    for (vertex_descriptor v : target_vertices)
      vertex_list.push_back(v);
    std::vector<CurvatureResult> results(vertex_list.size());
    vespa_shyx_air_remesh_internals::RemeshFor(
      static_cast<vtkIdType>(vertex_list.size()), [&](vtkIdType begin, vtkIdType end) {
        // Maps holding face measures are read-only here. Each worker owns the
        // on-demand patch cache, normal/point buffers, BFS queue and visit stamps.
        auto worker = *this;
        worker.face_points.reserve(3);
        worker.face_normals.reserve(3);
        worker.ball_points.reserve(3);
        worker.neighborhood_queue.reserve(32);
        for (vtkIdType i = begin; i < end; ++i)
          results[i] = worker.compute_curvature(vertex_list[i]);
      });
    // The public ICC API also accepts associative property maps. Commit outside
    // workers so those maps never receive concurrent insertions.
    for (std::size_t i = 0; i < vertex_list.size(); ++i)
    {
      const auto v = vertex_list[i];
      if (is_mean_curvature_selected)
        put(mean_curvature_map, v, results[i].mean);
      if (is_Gaussian_curvature_selected)
        put(gaussian_curvature_map, v, results[i].gaussian);
      if (is_principal_curvatures_and_directions_selected)
        put(principal_curvatures_and_directions_map, v, results[i].principal);
    }
  }
};

} // namespace internal

/**
* \ingroup PMP_corrected_curvatures_grp
*
* computes the interpolated corrected curvatures across the mesh `pmesh`.
* By providing mean, Gaussian and/or principal curvature and direction property maps as named parameters, the user
* can choose which quantities to compute.
*
* \note This function depends on the \eigen 3.1 (or later) library.
*
* @tparam PolygonMesh a model of `FaceListGraph`.
* @tparam NamedParameters a sequence of \ref bgl_namedparameters "Named Parameters".
*
* @param pmesh the polygon mesh.
* @param np an optional sequence of \ref bgl_namedparameters "Named Parameters" among the ones listed below.
*        `GT` stands for the type of the object provided to the named parameter `geom_traits()`.
*
* \cgalNamedParamsBegin
*
*   \cgalParamNBegin{vertex_mean_curvature_map}
*     \cgalParamDescription{a property map associating mean curvatures to the vertices of `pmesh`.}
*     \cgalParamType{a class model of `WritablePropertyMap` with
*                    `boost::graph_traits<PolygonMesh>::%vertex_descriptor`
*                    as key type and `GT::FT` as value type}
*     \cgalParamExtra{If this parameter is omitted, mean curvatures will not be computed.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{vertex_Gaussian_curvature_map}
*     \cgalParamDescription{a property map associating Gaussian curvatures to the vertices of `pmesh`.}
*     \cgalParamType{a class model of `WritablePropertyMap` with
*                    `boost::graph_traits<PolygonMesh>::%vertex_descriptor`
*                    as key type and `GT::FT` as value type.}
*     \cgalParamExtra{If this parameter is omitted, Gaussian curvatures will not be computed.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{vertex_principal_curvatures_and_directions_map}
*     \cgalParamDescription{a property map associating principal curvatures and directions to the vertices of `pmesh`.}
*     \cgalParamType{a class model of `WritablePropertyMap` with
*                    `boost::graph_traits<PolygonMesh>::%vertex_descriptor`
*                    as key type and `Custom_principal_curvatures_and_directions<GT>` as value type.}
*     \cgalParamExtra{If this parameter is omitted, principal curvatures and directions will not be computed.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{ball_radius}
*     \cgalParamDescription{a strictly positive scalar value specifying the radius used for expanding curvature measures
*                           by summing measures of faces inside a ball of this radius centered at the
*                           vertex expanded from. The summed face measures are weighted by their
*                           inclusion ratio inside this ball.}
*     \cgalParamType{`GT::FT`}
*     \cgalParamDefault{`-1`}
*     \cgalParamExtra{If this parameter is omitted (`-1`), the expansion is then just a sum of
*                     measures on faces around the vertex.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{vertex_point_map}
*     \cgalParamDescription{a property map associating points to the vertices of `pmesh`.}
*     \cgalParamType{a class model of `ReadablePropertyMap` with
*                    `boost::graph_traits<PolygonMesh>::%vertex_descriptor`
*                    as key type and `GT::Point_3` as value type.}
*     \cgalParamDefault{`boost::get(CGAL::vertex_point, pmesh)`.}
*     \cgalParamExtra{If this parameter is omitted, an internal property map for
*                     `CGAL::vertex_point_t` must be available in `PolygonMesh`.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{vertex_normal_map}
*     \cgalParamDescription{a property map associating normal vectors to the vertices of `pmesh`.}
*     \cgalParamType{a class model of `ReadablePropertyMap` with
*                    `boost::graph_traits<PolygonMesh>::%vertex_descriptor`
*                    as key type and `GT::Vector_3` as value type.}
*     \cgalParamDefault{`get(CGAL::dynamic_vertex_property_t<GT::Vector_3>(), pmesh)`.}
*     \cgalParamExtra{If this parameter is omitted, vertex normals will be
*                     computed using `compute_vertex_normals()`.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{geom_traits}
*     \cgalParamDescription{an instance of a geometric traits class.}
*     \cgalParamType{a class model of `Kernel`}
*     \cgalParamDefault{a \cgal Kernel deduced from the point type, using `CGAL::Kernel_traits`.}
*     \cgalParamExtra{The geometric traits class must be compatible with the vertex point type.}
*   \cgalParamNEnd
*
* \cgalNamedParamsEnd
*
*/
template<typename PolygonMesh,
         typename  CGAL_NP_TEMPLATE_PARAMETERS>
void custom_interpolated_corrected_curvatures(const PolygonMesh& pmesh,
                                       const CGAL_NP_CLASS& np = CGAL::Polygon_mesh_processing::parameters::default_values(),
                                       const CGAL_Surface* vespa_dual_normal_property_host = nullptr,
                                       int neighborhood_rings = 0,
                                       const std::vector<typename boost::graph_traits<PolygonMesh>::vertex_descriptor>*
                                         target_vertices = nullptr)
{
  internal::Custom_interpolated_corrected_curvatures_computer<PolygonMesh, CGAL_NP_CLASS>(
    pmesh, np, vespa_dual_normal_property_host, neighborhood_rings, target_vertices);
}

/**
* \ingroup PMP_corrected_curvatures_grp
* computes the interpolated corrected curvatures at a vertex `v`.
* By providing mean, Gaussian and/or principal curvature and direction property maps as named parameters, the user
* can choose which quantities to compute.
*
* \note This function depends on the \eigen 3.1 (or later) library.
*
* @tparam PolygonMesh a model of `FaceListGraph`.
* @tparam VertexDescriptor must be convertible to `boost::graph_traits<PolygonMesh>::%vertex_descriptor`.
* @tparam NamedParameters a sequence of \ref bgl_namedparameters "Named Parameters".
*
* @param pmesh the polygon mesh.
* @param v the vertex of `pmesh` to compute the curvatures at.
* @param np an optional sequence of \ref bgl_namedparameters "Named Parameters" among the ones listed below.
*        `GT` stands for the type of the object provided to the named parameter `geom_traits()`.
*
* \cgalNamedParamsBegin
*
*   \cgalParamNBegin{vertex_mean_curvature}
*     \cgalParamDescription{a reference to a scalar value to store the mean curvature at the vertex `v`.}
*     \cgalParamType{`std::reference_wrapper<GT::FT>`.}
*     \cgalParamExtra{If this parameter is omitted, mean curvature will not be computed.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{vertex_Gaussian_curvature}
*     \cgalParamDescription{a reference to a scalar value to store the Gaussian curvature at the vertex `v`.}
*     \cgalParamType{`std::reference_wrapper<GT::FT>`.}
*     \cgalParamExtra{If this parameter is omitted, Gaussian curvature will not be computed.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{vertex_principal_curvatures_and_directions}
*     \cgalParamDescription{a reference to a `Custom_principal_curvatures_and_directions<GT>` object to store the principal curvatures and directions at the vertex `v`.}
*     \cgalParamType{`std::reference_wrapper<Custom_principal_curvatures_and_directions<GT>>`.}
*     \cgalParamExtra{If this parameter is omitted, principal curvatures and directions will not be computed.}
*  \cgalParamNEnd
*
*   \cgalParamNBegin{ball_radius}
*     \cgalParamDescription{a scalar value specifying the radius used for expanding curvature measures
*                           by summing measures of faces inside a ball of this radius centered at the
*                           vertex expanded from. The summed face measures are weighted by their
*                           inclusion ratio inside this ball.}
*     \cgalParamType{`GT::FT`}
*     \cgalParamDefault{`-1`}
*     \cgalParamExtra{If this parameter is omitted (`-1`), the expansion is then just a sum of
*                     measures on faces around the vertex.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{vertex_point_map}
*     \cgalParamDescription{a property map associating points to the vertices of `pmesh`.}
*     \cgalParamType{a class model of `ReadablePropertyMap` with
*                    `boost::graph_traits<PolygonMesh>::%vertex_descriptor`
*                    as key type and `GT::Point_3` as value type.}
*     \cgalParamDefault{`boost::get(CGAL::vertex_point, pmesh)`.}
*     \cgalParamExtra{If this parameter is omitted, an internal property map for
*                     `CGAL::vertex_point_t` must be available in `PolygonMesh`.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{vertex_normal_map}
*     \cgalParamDescription{a property map associating normal vectors to the vertices of `pmesh`.}
*     \cgalParamType{a class model of `ReadablePropertyMap` with
*                    `boost::graph_traits<PolygonMesh>::%vertex_descriptor`
*                    as key type and `GT::Vector_3` as value type.}
*     \cgalParamDefault{`get(CGAL::dynamic_vertex_property_t<GT::Vector_3>(), pmesh)`.}
*     \cgalParamExtra{If this parameter is omitted, vertex normals will be
*                     computed using `compute_vertex_normals()`.}
*   \cgalParamNEnd
*
*   \cgalParamNBegin{geom_traits}
*     \cgalParamDescription{an instance of a geometric traits class.}
*     \cgalParamType{a class model of `Kernel`}
*     \cgalParamDefault{a \cgal Kernel deduced from the point type, using `CGAL::Kernel_traits`.}
*     \cgalParamExtra{The geometric traits class must be compatible with the vertex point type.}
*   \cgalParamNEnd
*
* \cgalNamedParamsEnd
*/
template<typename VertexDescriptor,
         typename PolygonMesh,
         typename CGAL_NP_TEMPLATE_PARAMETERS>
void custom_interpolated_corrected_curvatures(VertexDescriptor v,
                                       const PolygonMesh& pmesh,
                                       const CGAL_NP_CLASS& np = CGAL::Polygon_mesh_processing::parameters::default_values(),
                                       const CGAL_Surface* vespa_dual_normal_property_host = nullptr)
{
  internal::custom_interpolated_corrected_curvatures_one_vertex(
    pmesh, v, np, vespa_dual_normal_property_host);
}

} // namespace vespa_shyx

#endif // VESPA_SHYX_CUSTOM_INTERPOLATED_CORRECTED_CURVATURES_H
