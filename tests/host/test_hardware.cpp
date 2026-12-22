#include "Hydruino.h"
#include <cassert>
#include <cmath>
#include <iostream>

static void testHardwareBasics()
{
    Hydruino controller;
    controller.init();

    auto pump = controller.addWaterPumpRelay(5);
    assert(pump);
    assert(pump->getOutputPin().isValid());

    HydroCalibrationData calibration(pump->getId(), Hydro_UnitsType_Raw_1);
    calibration.setFromTwoPoints(0.0f, 0.0f, 1.0f, 1.0f);
    pump->setUserCalibrationData(&calibration);
    assert(pump->getUserCalibrationData() != nullptr);
    controller.clearUserCalibrations();
    assert(pump->getUserCalibrationData() == nullptr);

    pump->setEnableMode(Hydro_EnableMode_Highest);
    HydroActivationHandle handle = pump->enableActuator(Hydro_DirectionMode_Forward, 0.5f, (millis_t)-1, true);
    pump->update();
    assert(pump->isEnabled());

    handle.unset();
    pump->update();
    assert(!pump->isEnabled());

    auto source = controller.addFreshWaterMain();
    auto destination = controller.addFeedWaterReservoir(1000.0f, false);
    assert(source && destination);

    pump->setSourceReservoir(source);
    pump->setDestinationReservoir(destination);
    assert(pump->getSourceReservoirAttachment().getKey() == source->getKey());
    assert(pump->getDestinationReservoirAttachment().getKey() == destination->getKey());
}

static void testRelayPumpVolumeStopsWhenDisabled()
{
    (void)millis();
    Hydruino controller;
    controller.init(Hydro_SystemMode_Recycling, Hydro_MeasurementMode_Metric);

    auto source = controller.addFluidReservoir(Hydro_ReservoirType_FreshWater, 100.0f, false);
    auto destination = controller.addFeedWaterReservoir(100.0f, false);
    auto pump = controller.addWaterPumpRelay(6);
    assert(source && destination && pump);

    source->setVolumeUnits(Hydro_UnitsType_LiqVolume_Liters);
    destination->setVolumeUnits(Hydro_UnitsType_LiqVolume_Liters);
    source->getWaterVolumeSensorAttachment().setMeasurement(50.0f, Hydro_UnitsType_LiqVolume_Liters);
    destination->getWaterVolumeSensorAttachment().setMeasurement(10.0f, Hydro_UnitsType_LiqVolume_Liters);

    pump->setFlowRateUnits(Hydro_UnitsType_LiqFlowRate_LitersPerMin);
    pump->setContinuousFlowRate(HydroSingleMeasurement(60.0f, Hydro_UnitsType_LiqFlowRate_LitersPerMin)); // 1.0 L/s
    pump->setSourceReservoir(source);
    pump->setDestinationReservoir(destination);
    pump->setEnableMode(Hydro_EnableMode_Highest);

    delay(500); // Ensure uptime exceeds the run duration so any stale-start leak is caught.

    // Cycle 1: run past HYDRO_ACT_PUMPCALC_UPDATEMS, stop, and keep updating while idle.
    uint32_t tStart = millis();
    HydroActivationHandle handle = pump->enableActuator(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1, true);
    pump->update();
    delay(300);
    pump->update();
    handle.unset();
    pump->update();
    uint32_t tStop = millis();
    assert(!pump->isEnabled());

    float srcAfterStop = source->getWaterVolumeSensorAttachment().getMeasurementValue();
    float dstAfterStop = destination->getWaterVolumeSensorAttachment().getMeasurementValue();
    float transferred1 = dstAfterStop - 10.0f;
    float expected1 = (tStop - tStart) / 1000.0f;
    assert(transferred1 > 0.2f);
    assert(std::fabs(transferred1 - expected1) < 0.05f);
    assert(std::fabs((srcAfterStop + dstAfterStop) - 60.0f) < 0.01f);

    delay(300);
    pump->update();
    delay(300);
    pump->update();
    assert(std::fabs(source->getWaterVolumeSensorAttachment().getMeasurementValue() - srcAfterStop) < 1e-5f);
    assert(std::fabs(destination->getWaterVolumeSensorAttachment().getMeasurementValue() - dstAfterStop) < 1e-5f);

    // Cycle 2: re-enable cleanly and verify no stale start time carries over.
    uint32_t tStart2 = millis();
    handle = pump->enableActuator(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1, true);
    pump->update();
    delay(300);
    handle.unset();
    pump->update();
    uint32_t tStop2 = millis();
    assert(!pump->isEnabled());

    float srcAfterStop2 = source->getWaterVolumeSensorAttachment().getMeasurementValue();
    float dstAfterStop2 = destination->getWaterVolumeSensorAttachment().getMeasurementValue();
    float transferred2 = dstAfterStop2 - dstAfterStop;
    float expected2 = (tStop2 - tStart2) / 1000.0f;
    assert(transferred2 > 0.2f);
    assert(std::fabs(transferred2 - expected2) < 0.05f);
    assert(std::fabs((srcAfterStop2 + dstAfterStop2) - 60.0f) < 0.01f);

    delay(300);
    pump->update();
    assert(std::fabs(source->getWaterVolumeSensorAttachment().getMeasurementValue() - srcAfterStop2) < 1e-5f);
    assert(std::fabs(destination->getWaterVolumeSensorAttachment().getMeasurementValue() - dstAfterStop2) < 1e-5f);

    // Short pulse (< HYDRO_ACT_PUMPCALC_UPDATEMS): must not trigger phantom accumulation later while idle.
    handle = pump->enableActuator(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1, true);
    pump->update();
    delay(20);
    handle.unset();
    pump->update();
    float srcAfterShort = source->getWaterVolumeSensorAttachment().getMeasurementValue();
    float dstAfterShort = destination->getWaterVolumeSensorAttachment().getMeasurementValue();
    delay(300);
    pump->update();
    assert(std::fabs(source->getWaterVolumeSensorAttachment().getMeasurementValue() - srcAfterShort) < 1e-5f);
    assert(std::fabs(destination->getWaterVolumeSensorAttachment().getMeasurementValue() - dstAfterShort) < 1e-5f);

    // Zero flow rate edge case: remains finite with zero volume change.
    pump->setContinuousFlowRate(HydroSingleMeasurement(0.0f, Hydro_UnitsType_LiqFlowRate_LitersPerMin));
    handle = pump->enableActuator(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1, true);
    pump->update();
    delay(300);
    handle.unset();
    pump->update();
    delay(300);
    pump->update();
    float srcAfterZero = source->getWaterVolumeSensorAttachment().getMeasurementValue();
    float dstAfterZero = destination->getWaterVolumeSensorAttachment().getMeasurementValue();
    assert(std::isfinite(srcAfterZero) && std::isfinite(dstAfterZero));
    assert(std::fabs(srcAfterZero - srcAfterShort) < 1e-5f);
    assert(std::fabs(dstAfterZero - dstAfterShort) < 1e-5f);
}

int main()
{
    testHardwareBasics();
    testRelayPumpVolumeStopsWhenDisabled();
    std::cout << "PASS Hydruino hardware" << std::endl;
    return 0;
}
