// SPDX-FileCopyrightText: Copyright (c) Ken Martin, Will Schroeder, Bill Lorensen
// SPDX-License-Identifier: BSD-3-Clause

/*=========================================================================

  Program:   Visualization Toolkit
  Module:    Copyright.txt

Copyright (c) 1993-2015 Ken Martin, Will Schroeder, Bill Lorensen
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

 * Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.

 * Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

 * Neither name of Ken Martin, Will Schroeder, or Bill Lorensen nor the names
   of any contributors may be used to endorse or promote products derived
   from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS ``AS IS''
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE AUTHORS OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

=========================================================================*/

// Private batch-query adapter derived from VTK 9.5.2 vtkStaticCellLocator.cxx.
// Retains its grid, bin ordering, bounds arithmetic and EvaluatePosition calls.
// Query workspaces reuse the heap/weights and clear only touched bitset words.
// Equal-distance candidates fall back to the host locator's tie-breaking order.
#ifndef vtkVESPAClosestCellQuery_h
#define vtkVESPAClosestCellQuery_h

#include <vtkBoundingBox.h>
#include <vtkGenericCell.h>
#include <vtkMath.h>
#include <vtkPolyData.h>
#include <vtkSMPTools.h>
#include <vtkStaticCellLocator.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace vespa
{
class ClosestCellQuery
{
  struct Fragment
  {
    int CellId;
    int BinId;
    bool operator<(const Fragment& other) const { return this->BinId < other.BinId; }
  };

public:
  struct Workspace
  {
    using Node = std::pair<double, vtkIdType>;
    std::vector<std::uint64_t> Queued;
    std::vector<std::size_t> Touched;
    std::vector<Node> Heap;
    std::vector<double> Weights;

    void Reset(std::size_t words, std::size_t weights)
    {
      for (auto word : this->Touched)
        this->Queued[word] = 0;
      this->Touched.clear();
      this->Queued.resize(words, 0);
      this->Heap.clear();
      this->Weights.resize(weights);
    }
    bool Mark(vtkIdType bin)
    {
      const auto word = static_cast<std::size_t>(bin) / 64;
      const auto mask = std::uint64_t{ 1 } << (bin % 64);
      auto& bits = this->Queued[word];
      if (bits & mask)
        return false;
      if (!bits)
        this->Touched.push_back(word);
      bits |= mask;
      return true;
    }
    void Push(double distance, vtkIdType bin)
    {
      this->Heap.emplace_back(distance, bin);
      std::push_heap(this->Heap.begin(), this->Heap.end(), std::greater<Node>{});
    }
  };

  explicit ClosestCellQuery(vtkStaticCellLocator* reference)
    : Reference(reference), Input(vtkPolyData::SafeDownCast(reference->GetDataSet()))
  {
    if (!this->Input || !reference->GetAutomatic() || reference->GetLargeIds())
      return;
    const vtkIdType cells = this->Input->GetNumberOfCells();
    if (cells <= 0 || cells >= VTK_INT_MAX)
      return;
    vtkBoundingBox box(this->Input->GetBounds());
    vtkIdType requested = static_cast<vtkIdType>(
      static_cast<double>(cells) / reference->GetNumberOfCellsPerNode());
    requested = std::min(requested, reference->GetMaxNumberOfBuckets());
    box.ComputeDivisions(requested, this->Bounds, this->Divisions);
    for (int c = 0; c < 3; ++c)
    {
      if (this->Divisions[c] != reference->GetDivisions()[c])
        return;
      this->H[c] = (this->Bounds[2 * c + 1] - this->Bounds[2 * c]) / this->Divisions[c];
      this->InverseH[c] = 1.0 / this->H[c];
    }
    const vtkIdType bins = static_cast<vtkIdType>(this->Divisions[0]) *
      this->Divisions[1] * this->Divisions[2];
    if (bins <= 0 || bins >= VTK_INT_MAX)
      return;
    this->CellBounds.resize(static_cast<std::size_t>(cells) * 6);
    std::vector<vtkIdType> counts(static_cast<std::size_t>(cells) + 1);
    // Trigger vtkPolyData's lazy initialization before parallel access.
    this->Input->GetCellBounds(0, this->CellBounds.data());
    vtkSMPTools::For(0, cells, [&](vtkIdType begin, vtkIdType end) {
      for (vtkIdType cell = begin; cell < end; ++cell)
      {
        double* bounds = this->CellBounds.data() + 6 * cell;
        this->Input->GetCellBounds(cell, bounds);
        int lo[3], hi[3];
        this->CellBins(bounds, lo, hi);
        vtkIdType count = hi[0] - lo[0] + 1;
        count *= hi[1] - lo[1] + 1;
        count *= hi[2] - lo[2] + 1;
        counts[cell] = count;
      }
    });
    vtkIdType fragments = 0;
    for (vtkIdType cell = 0; cell < cells; ++cell)
    {
      const auto count = counts[cell];
      counts[cell] = fragments;
      if (count < 0 || count >= VTK_INT_MAX - fragments)
      {
        this->CellBounds.clear();
        return; // The host handles indices too large for the compact map.
      }
      fragments += count;
    }
    this->Map.resize(static_cast<std::size_t>(fragments));
    vtkSMPTools::For(0, cells, [&](vtkIdType begin, vtkIdType end) {
      for (vtkIdType cell = begin; cell < end; ++cell)
      {
        auto* fragment = this->Map.data() + counts[cell];
        int lo[3], hi[3];
        this->CellBins(this->CellBounds.data() + 6 * cell, lo, hi);
        for (int k = lo[2]; k <= hi[2]; ++k)
          for (int j = lo[1]; j <= hi[1]; ++j)
            for (int i = lo[0]; i <= hi[0]; ++i)
              *fragment++ = { static_cast<int>(cell), static_cast<int>(this->Bin(i, j, k)) };
      }
    });
    vtkSMPTools::Sort(this->Map.begin(), this->Map.end());
    this->Offsets.resize(static_cast<std::size_t>(bins) + 1);
    std::size_t cursor = 0;
    for (vtkIdType bin = 0; bin < bins; ++bin)
    {
      this->Offsets[bin] = static_cast<int>(cursor);
      while (cursor < this->Map.size() && this->Map[cursor].BinId == bin)
        ++cursor;
    }
    this->Offsets[bins] = static_cast<int>(cursor);
    this->MaxCellSize = static_cast<std::size_t>(this->Input->GetMaxCellSize());
    this->Ready = true;
  }

  void FindClosestPoint(const double x[3], double closest[3], vtkGenericCell* cell,
    vtkIdType& closestId, int& closestSubId, double& minDistance, Workspace& work) const
  {
    if (!this->Ready || !std::isfinite(x[0]) || !std::isfinite(x[1]) || !std::isfinite(x[2]))
    {
      this->Reference->FindClosestPoint(x, closest, cell, closestId, closestSubId, minDistance);
      return;
    }
    work.Reset((this->Offsets.size() - 1 + 63) / 64, this->MaxCellSize);
    int ijk[3];
    this->Indices(x, ijk);
    auto bin = this->Bin(ijk[0], ijk[1], ijk[2]);
    work.Mark(bin);
    work.Push(0.0, bin);
    minDistance = vtkMath::Inf();
    bool tied = false;
    while (!work.Heap.empty())
    {
      const auto top = work.Heap.front();
      if (top.first > minDistance)
        break;
      bin = top.second;
      std::pop_heap(work.Heap.begin(), work.Heap.end(), std::greater<Workspace::Node>{});
      work.Heap.pop_back();
      for (int j = this->Offsets[bin]; j < this->Offsets[bin + 1]; ++j)
      {
        const vtkIdType candidate = this->Map[j].CellId;
        // <= also detects possible exact ties, delegated to the original locator.
        const double boundsDistance = Distance2(x, this->CellBounds.data() + 6 * candidate);
        if (boundsDistance <= minDistance)
        {
          this->Input->GetCell(candidate, cell);
          double point[3], pcoords[3], distance;
          int subId;
          const int status = cell->EvaluatePosition(x, point, subId, pcoords, distance, work.Weights.data());
          if (status != -1 && boundsDistance < minDistance && distance < minDistance)
          {
            minDistance = distance;
            closestId = candidate;
            closestSubId = subId;
            std::copy(point, point + 3, closest);
            tied = false;
          }
          else if (status != -1 && distance <= minDistance && candidate != closestId)
            tied = true;
        }
      }
      this->Indices(bin, ijk);
      const int lo[3] = { std::max(ijk[0] - 1, 0), std::max(ijk[1] - 1, 0), std::max(ijk[2] - 1, 0) };
      const int hi[3] = { std::min(ijk[0] + 1, this->Divisions[0] - 1),
        std::min(ijk[1] + 1, this->Divisions[1] - 1), std::min(ijk[2] + 1, this->Divisions[2] - 1) };
      for (int i = lo[0]; i <= hi[0]; ++i)
        for (int j = lo[1]; j <= hi[1]; ++j)
          for (int k = lo[2]; k <= hi[2]; ++k)
          {
            bin = this->Bin(i, j, k);
            if (work.Mark(bin))
            {
              double bounds[6];
              bounds[0] = this->Bounds[0] + i * this->H[0];
              bounds[2] = this->Bounds[2] + j * this->H[1];
              bounds[4] = this->Bounds[4] + k * this->H[2];
              bounds[1] = bounds[0] + this->H[0];
              bounds[3] = bounds[2] + this->H[1];
              bounds[5] = bounds[4] + this->H[2];
              work.Push(Distance2(x, bounds), bin);
            }
          }
    }
    if (tied)
      this->Reference->FindClosestPoint(x, closest, cell, closestId, closestSubId, minDistance);
  }

private:
  static double Distance2(const double x[3], const double bounds[6])
  {
    double delta[3];
    delta[0] = x[0] < bounds[0] ? bounds[0] - x[0] : (x[0] > bounds[1] ? x[0] - bounds[1] : 0.0);
    delta[1] = x[1] < bounds[2] ? bounds[2] - x[1] : (x[1] > bounds[3] ? x[1] - bounds[3] : 0.0);
    delta[2] = x[2] < bounds[4] ? bounds[4] - x[2] : (x[2] > bounds[5] ? x[2] - bounds[5] : 0.0);
    return vtkMath::SquaredNorm(delta);
  }
  void Indices(const double x[3], int ijk[3]) const
  {
    for (int c = 0; c < 3; ++c)
    {
      ijk[c] = static_cast<int>((x[c] - this->Bounds[2 * c]) * this->InverseH[c]);
      ijk[c] = std::max(0, std::min(ijk[c], this->Divisions[c] - 1));
    }
  }
  void Indices(vtkIdType bin, int ijk[3]) const
  {
    ijk[0] = static_cast<int>(bin % this->Divisions[0]);
    const auto rest = bin / this->Divisions[0];
    ijk[1] = static_cast<int>(rest % this->Divisions[1]);
    ijk[2] = static_cast<int>(rest / this->Divisions[1]);
  }
  vtkIdType Bin(int i, int j, int k) const
  {
    return i + j * static_cast<vtkIdType>(this->Divisions[0]) +
      k * static_cast<vtkIdType>(this->Divisions[0]) * this->Divisions[1];
  }
  void CellBins(const double bounds[6], int lo[3], int hi[3]) const
  {
    const double min[3] = { bounds[0], bounds[2], bounds[4] };
    const double max[3] = { bounds[1], bounds[3], bounds[5] };
    this->Indices(min, lo);
    this->Indices(max, hi);
  }
  vtkStaticCellLocator* Reference;
  vtkPolyData* Input;
  bool Ready = false;
  int Divisions[3]{};
  double Bounds[6]{}, H[3]{}, InverseH[3]{};
  std::size_t MaxCellSize = 0;
  std::vector<double> CellBounds;
  std::vector<Fragment> Map;
  std::vector<int> Offsets;
};
}
#endif
