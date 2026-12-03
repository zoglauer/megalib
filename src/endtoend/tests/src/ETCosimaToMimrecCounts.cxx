/*
 * ETCosimaToMimrecCounts.cxx
 *
 * Copyright (C) by the MEGAlib contributors.
 *
 * This file is part of MEGAlib.
 *
 * MEGAlib is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * MEGAlib is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public
 * License (License.md) for more details.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "ETCosimaToMimrecCounts.h"

// Standard libs:
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

// ROOT libs:
#include "TH1.h"
#include "TLine.h"


////////////////////////////////////////////////////////////////////////////////


//! Run all tests
bool ETCosimaToMimrecCounts::RunTest()
{
  bool Passed = true;

  if (VerifyEnvironment() == false) {
    Summarize();
    return false;
  }

  // Create the reference scenario, the variations in time and flux, and the rotated directions
  vector<ETSimScenario> Scenarios = {
    Point("Reference", 30, 0, 1.0, 100), Point("DoubleTime", 30, 0, 1.0, 200), Point("DoubleFlux", 30, 0, 2.0, 100),
    Point("Azimuth90", 30, 90, 1.0, 100), Point("Azimuth180", 30, 180, 1.0, 100), Point("Azimuth270", 30, 270, 1.0, 100)
  };
  if (PrepareSimulations(Scenarios) == false) {
    Summarize();
    return false;
  }
  const MString Common = Scenarios[0].m_Directory;
  Passed = EvaluateTrue("CreateRevanConfiguration()", "revan", "The default revan configuration can be created", CreateRevanConfiguration(Common)) && Passed;
  Passed = EvaluateTrue("CreateMimrecConfiguration()", "mimrec", "The default mimrec configuration can be created", CreateMimrecConfiguration(Common)) && Passed;
  // Select an energy window around the line
  const vector<MString> Window = { "EventSelections.FirstEnergyWindow.Min=637", "EventSelections.FirstEnergyWindow.Max=687" };

  // The external programs run one after the other (deferred): the test driver already runs one test per core
  vector<future<bool>> Runs;
  for (const ETSimScenario& Scenario: Scenarios) {
    Runs.push_back(async(launch::deferred, [this, Scenario, Common, Window]() {
      if (SimulateAndReconstruct(Scenario, Common + "/revan.cfg") == false) {
        return false;
      }
      return Mimrec(Scenario, Common + "/mimrec.cfg", "-x", "selected.tra", Window);
    }));
  }
  vector<ETSimFileCoreData> Sims;
  vector<ETTraFileCoreData> Tras;
  vector<ETTraFileCoreData> Selected;
  bool AllRead = true;
  for (unsigned int s = 0; s < Scenarios.size(); ++s) {
    Passed = EvaluateTrue("Simulate()", Scenarios[s].m_Name, "Cosima, revan, and mimrec run through", Runs[s].get()) && Passed;
    Sims.push_back(ReadSim(Scenarios[s]));
    Tras.push_back(ReadTra(Scenarios[s]));
    Selected.push_back(ReadTraFile(Scenarios[s].m_Directory + "/selected.tra"));
    Passed = EvaluateTrue("ReadSim()", Scenarios[s].m_Name, "The sim and tra files can be read", Sims.back().m_FileSuccessfullyRead == true && Tras.back().m_FileSuccessfullyRead == true && Selected.back().m_FileSuccessfullyRead == true) && Passed;
    if (Sims.back().m_FileSuccessfullyRead == false || Tras.back().m_FileSuccessfullyRead == false || Selected.back().m_FileSuccessfullyRead == false) {
      AllRead = false;
    }
  }
  // Stop only now to report the failures of every scenario
  if (AllRead == false) {
    Summarize();
    return false;
  }

  // The summary: the arrival times of the triggered events, and the efficiency and Compton fraction of the scenarios
  TPad* TimePage = GetReport().AddPage("Arrival times of the triggered events, expected: uniform in the simulated time (red)", 3, 2);
  TPad* EfficiencyPage = GetReport().AddPage("Detection efficiency (left) and Compton fraction (right) of the scenarios, expected: the reference scenario (red)", 2, 1);
  TH1D* EfficiencyHistogram = new TH1D("", ";scenario;triggers / generated particles", Scenarios.size(), 0.5, Scenarios.size() + 0.5);
  TH1D* ComptonHistogram = new TH1D("", ";scenario;Compton events / triggers", Scenarios.size(), 0.5, Scenarios.size() + 0.5);
  for (TH1D* Histogram: { EfficiencyHistogram, ComptonHistogram }) {
    Histogram->SetStats(false);
    Histogram->SetMarkerStyle(20);
  }

  // Absolute counts, simulated time, uniform arrival times:
  for (unsigned int s = 0; s < Scenarios.size(); ++s) {
    const ETSimScenario& Sc = Scenarios[s];
    const ETSimFileCoreData& Sim = Sims[s];
    double Flux = 1.0;
    for (const MString& Line: Sc.m_SourceLines) {
      if (Line.BeginsWith("Flux ")) {
        Flux = atof(Line.Data() + 5);
      }
    }
    const double Expected = Flux*Sim.m_StartArea*Sc.m_Time;
    Passed = EvaluateNear("ReadSim()", Sc.m_Name + ", start area", "The start area of the far field source is the area of the surrounding sphere of the geometry (10 cm radius)", Sim.m_StartArea, c_Pi*10.0*10.0, 1e-3) && Passed;
    Passed = EvaluateNear("Simulate()", Sc.m_Name + ", time", "The simulated time is the requested time", Sim.m_SimulationTime, Sc.m_Time, 1e-6) && Passed;
    Passed = EvaluateNear("Simulate()", Sc.m_Name + ", generated", "The number of generated particles is flux * start area * time (5 sigma Poisson)", static_cast<double>(Sim.m_SimulatedParticles), Expected, MEndToEndResultList::c_PullLimit*sqrt(Expected)) && Passed;

    vector<double> Times;
    for (const shared_ptr<MSimEvent>& Event: Sim.m_Events) {
      Times.push_back(Event->GetTime().GetAsSeconds());
    }
    TimePage->cd(s + 1);
    GetReport().DrawHistogram(Sc.m_Name + ";time / s;events", Times, 50, 0.0, Sc.m_Time);
    const double Critical = 2.7/sqrt(static_cast<double>(Times.size()));
    const double Distance = UniformDistance(Times, Sc.m_Time);
    {
      // The expectation is the same number of events in every bin
      TLine* Expectation = new TLine(0.0, Times.size()/50.0, Sc.m_Time, Times.size()/50.0);
      Expectation->SetLineColor(kRed);
      Expectation->SetLineWidth(2);
      Expectation->Draw();
      // The distance of the KS test has no standard error: the critical distance is the limit
      ETMeasuredValue KS, KSExpected;
      KS.m_Value = Distance;
      Passed = CompareValues("Simulate()", Sc.m_Name + ", arrival times", "The arrival times of the triggered events are uniform in the simulated time (KS)", Sc.m_Name + "/KS distance of the arrival times", KS, KSExpected, Critical, false) && Passed;
      GetReport().DrawComparison(0, "KS distance", KS, KSExpected, Critical, false);
    }
    Passed = EvaluateTrue("Simulate()", Sc.m_Name + ", enough events", "The scenario has enough triggered events for the statistical checks (> 500)", Sim.m_Events.size() > 500) && Passed;
  }

  // Scaling with time and flux (the generated particles; independent of the detector):
  Passed = EvaluateNear("Scaling", "time", "Twice the time gives twice the generated particles", MStatistics::GetRatioSigma(static_cast<double>(Sims[1].m_SimulatedParticles), static_cast<double>(Sims[0].m_SimulatedParticles), 2.0), 0.0, MEndToEndResultList::c_PullLimit) && Passed;
  Passed = EvaluateNear("Scaling", "flux", "Twice the flux gives twice the generated particles", MStatistics::GetRatioSigma(static_cast<double>(Sims[2].m_SimulatedParticles), static_cast<double>(Sims[0].m_SimulatedParticles), 2.0), 0.0, MEndToEndResultList::c_PullLimit) && Passed;

  // Compare the efficiency and the Compton fraction of the scenarios:
  auto Efficiency = [&](unsigned int s, double& Successes, double& Trials) { Successes = static_cast<double>(Sims[s].m_Events.size()); Trials = static_cast<double>(Sims[s].m_SimulatedParticles); };
  auto ComptonFraction = [&](unsigned int s, double& Successes, double& Trials) { Successes = static_cast<double>(Tras[s].Count(MPhysicalEvent::c_Compton)); Trials = static_cast<double>(Sims[s].m_Events.size()); };
  double K0, N0, K1, N1;
  for (unsigned int s = 1; s < Scenarios.size(); ++s) {
    Efficiency(0, K0, N0);
    Efficiency(s, K1, N1);
    MString What = "The detection efficiency does not depend on the time and the flux";
    if (s >= 3) {
      What = "The detection efficiency is the same for a source direction rotated by 90, 180, and 270 degrees around the detector axis";
    }
    // The two-proportion z value has no uncertainty of its own, the scenarios share the reference: it is not a statistical pull, the limit is five
    ETMeasuredValue Difference, NoDifference;
    Difference.m_Value = MStatistics::GetProportionSigma(K0, N0, K1, N1);
    Passed = CompareValues("Efficiency", Scenarios[s].m_Name, What + " (two-proportion test)", Scenarios[s].m_Name + "/efficiency vs the reference scenario (two-proportion z)", Difference, NoDifference, MEndToEndResultList::c_PullLimit, false) && Passed;
    ComptonFraction(0, K0, N0);
    ComptonFraction(s, K1, N1);
    Difference.m_Value = MStatistics::GetProportionSigma(K0, N0, K1, N1);
    Passed = CompareValues("ComptonFraction", Scenarios[s].m_Name, "The fraction of reconstructed Compton events is the same as for the reference", Scenarios[s].m_Name + "/Compton fraction vs the reference scenario (two-proportion z)", Difference, NoDifference, MEndToEndResultList::c_PullLimit, false) && Passed;
  }

  for (unsigned int s = 0; s < Scenarios.size(); ++s) {
    Efficiency(s, K0, N0);
    EfficiencyHistogram->GetXaxis()->SetBinLabel(s + 1, Scenarios[s].m_Name.Data());
    EfficiencyHistogram->SetBinContent(s + 1, K0/N0);
    EfficiencyHistogram->SetBinError(s + 1, sqrt(K0*(1.0 - K0/N0))/N0);
    ComptonFraction(s, K0, N0);
    ComptonHistogram->GetXaxis()->SetBinLabel(s + 1, Scenarios[s].m_Name.Data());
    ComptonHistogram->SetBinContent(s + 1, K0/N0);
    ComptonHistogram->SetBinError(s + 1, sqrt(K0*(1.0 - K0/N0))/N0);
  }
  EfficiencyPage->cd(1);
  gPad->SetBottomMargin(0.2);
  EfficiencyHistogram->SetMinimum(0.0);
  EfficiencyHistogram->Draw("P E");
  TLine* EfficiencyExpectation = new TLine(0.5, EfficiencyHistogram->GetBinContent(1), Scenarios.size() + 0.5, EfficiencyHistogram->GetBinContent(1));
  EfficiencyExpectation->SetLineColor(kRed);
  EfficiencyExpectation->Draw();
  EfficiencyPage->cd(2);
  gPad->SetBottomMargin(0.2);
  ComptonHistogram->SetMinimum(0.0);
  ComptonHistogram->Draw("P E");
  TLine* ComptonExpectation = new TLine(0.5, ComptonHistogram->GetBinContent(1), Scenarios.size() + 0.5, ComptonHistogram->GetBinContent(1));
  ComptonExpectation->SetLineColor(kRed);
  ComptonExpectation->Draw();

  // Check the events which mimrec selects:
  for (unsigned int s = 0; s < Scenarios.size(); ++s) {
    set<int> ExpectedIDs;
    for (const shared_ptr<MComptonEvent>& Event: Tras[s].Compton()) {
      const double Total = Event->Eg() + Event->Ee();
      if (Total >= 637.0 && Total <= 687.0 && Tras[s].HasPhysicalScatterAngle(*Event) == true) {
        ExpectedIDs.insert(Event->GetId());
      }
    }
    set<int> SelectedIDs;
    unsigned int NotExpected = 0;
    for (const shared_ptr<MComptonEvent>& Event: Selected[s].Compton()) {
      SelectedIDs.insert(Event->GetId());
      if (ExpectedIDs.count(Event->GetId()) == 0) {
        ++NotExpected;
      }
    }
    unsigned int Missing = 0;
    for (int ID: ExpectedIDs) {
      if (SelectedIDs.count(ID) == 0) {
        ++Missing;
      }
    }
    const unsigned int NotCompton = Selected[s].m_Events.size() - Selected[s].Count(MPhysicalEvent::c_Compton);
    const unsigned int Duplicates = Selected[s].Compton().size() - SelectedIDs.size();
    Passed = EvaluateTrue("Mimrec", Scenarios[s].m_Name + ", expected events", "The energy window contains more than 100 Compton events with a physical scatter angle", ExpectedIDs.size() > 100) && Passed;
    Passed = Evaluate("Mimrec", Scenarios[s].m_Name + ", event type", "Every event which mimrec extracts is a Compton event", NotCompton, 0U) && Passed;
    Passed = Evaluate("Mimrec", Scenarios[s].m_Name + ", subset", "Every event which mimrec extracts is a Compton event in the energy window of the own analysis", NotExpected, 0U) && Passed;
    Passed = Evaluate("Mimrec", Scenarios[s].m_Name + ", duplicates", "Mimrec extracts every event only once", Duplicates, 0U) && Passed;
    Passed = Evaluate("Mimrec", Scenarios[s].m_Name + ", completeness", "Mimrec extracts all Compton events of the energy window with a physical scatter angle", Missing, 0U) && Passed;
    if (s > 0) {
      Passed = EvaluateNear("MimrecEfficiency", Scenarios[s].m_Name, "The number of events selected by mimrec per generated particle is the same as for the reference (two-proportion test)", MStatistics::GetProportionSigma(static_cast<double>(Selected[0].Count(MPhysicalEvent::c_Compton)), static_cast<double>(Sims[0].m_SimulatedParticles), static_cast<double>(Selected[s].Count(MPhysicalEvent::c_Compton)), static_cast<double>(Sims[s].m_SimulatedParticles)), 0.0, MEndToEndResultList::c_PullLimit) && Passed;
    }
  }

  Summarize();
  return Passed;
}


////////////////////////////////////////////////////////////////////////////////


//! Return the scenario of a point source (polar angle and azimuth in degree) with a flux in ph/cm2/s
ETSimScenario ETCosimaToMimrecCounts::Point(const MString& Name, double Theta, double Phi, double Flux, double Time) const
{
  ETSimScenario Scenario;
  Scenario.m_Name = Name;
  Scenario.m_Time = Time;
  Scenario.SetFarFieldPointSource(Theta, Phi, "Mono 662", Flux);
  return Scenario;
}


////////////////////////////////////////////////////////////////////////////////


//! Return the KS distance of the times from the uniform distribution in [0, T]
double ETCosimaToMimrecCounts::UniformDistance(vector<double> Times, double Duration)
{
  sort(Times.begin(), Times.end());
  double Distance = 0.0;
  for (unsigned int i = 0; i < Times.size(); ++i) {
    const double Fraction = Times[i]/Duration;
    Distance = max(Distance, max(fabs(Fraction - static_cast<double>(i)/Times.size()), fabs(Fraction - static_cast<double>(i + 1)/Times.size())));
  }
  return Distance;
}


////////////////////////////////////////////////////////////////////////////////


int main()
{
  // Initialize global MEGAlib variables, especially mgui, etc.
  if (MGlobal::Initialize("ETCosimaToMimrecCounts", "end-to-end test: counts") == false) {
    return 1;
  }

  ETCosimaToMimrecCounts Test;
  if (Test.Run() == true) {
    return 0;
  }
  return 1;
}


// ETCosimaToMimrecCounts.cxx: the end...
////////////////////////////////////////////////////////////////////////////////
