#include "Hydruino.h"
#include <cassert>
#include <cmath>
#include <iostream>


// A manually advanced 32-bit Arduino clock makes boundary cases exact and repeatable.
static void testActivationAccounting()
{
    hostSetMillis(500);
    Hydruino controller;
    controller.init();
    auto actuator = controller.addGrowLightsRelay(5);
    assert(actuator);
    actuator->setEnableMode(Hydro_EnableMode_InOrder);
    HydroActivationHandle handle = actuator->enableActuator(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1, true);
    actuator->update();
    assert(handle.isActive());
    hostAdvanceMillis(100);
    actuator->update();
    assert(handle.getTimeActive() == 100);
    hostAdvanceMillis(50);
    actuator->update();
    assert(handle.getTimeActive() == 150);
    handle.unset();
    actuator->update();
    hostAdvanceMillis(300);
    actuator->update();
    assert(handle.getTimeActive() == 150);
    assert(!actuator->isEnabled());

    hostSetMillis(UINT32_MAX - 49);
    HydroActivationHandle timed = actuator->enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100, true);
    actuator->update();
    hostAdvanceMillis(80); // rollover
    actuator->update();
    assert(timed.getTimeLeft() == 20);
    hostAdvanceMillis(20); // exact expiry
    actuator->update();
    assert(timed.isDone() && !timed.isActive());
    assert(timed.getTimeActive() == 100);
    assert(!actuator->isEnabled());

    // A timed dwell at the head of a serial queue holds the output off, then releases it.
    hostSetMillis(UINT32_MAX - 49);
    auto dwell = actuator->HydroActuator::enableActuator(Hydro_DirectionMode_Stop, 0.0f, 100, true);
    auto queued = actuator->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100, true);
    actuator->update();
    assert(dwell.isActive() && !actuator->isEnabled() && !queued.isActive());
    hostAdvanceMillis(80);
    actuator->update();
    assert(dwell.getTimeLeft() == 20 && queued.getTimeLeft() == 100 && !actuator->isEnabled());
    hostAdvanceMillis(20);
    actuator->update();
    assert(dwell.isDone() && dwell.getTimeActive() == 100 && !dwell.isActive());
    assert(queued.isActive() && queued.getTimeLeft() == 100 && actuator->isEnabled());

    // A timed stop can also override an already-energized output.
    actuator->setEnableMode(Hydro_EnableMode_Lowest);
    hostAdvanceMillis(25);
    auto pause = actuator->HydroActuator::enableActuator(Hydro_DirectionMode_Stop, 0.0f, 50, true);
    actuator->update();
    assert(pause.isActive() && !queued.isActive() && !actuator->isEnabled());
    hostAdvanceMillis(50);
    actuator->update();
    assert(pause.isDone() && pause.getTimeActive() == 50);
    assert(queued.isActive() && queued.getTimeLeft() == 75 && actuator->isEnabled());
    hostAdvanceMillis(75);
    actuator->update();
    assert(queued.isDone() && queued.getTimeActive() == 100 && !actuator->isEnabled());

    // An inactive zero-duration request must not stall a nonzero request.
    auto zero = actuator->HydroActuator::enableActuator(Hydro_DirectionMode_Stop, 0.0f, 0, true);
    auto next = actuator->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 10, true);
    actuator->update();
    assert(zero.isDone() && !zero.isActive() && next.isActive() && actuator->isEnabled());
    hostAdvanceMillis(10);
    actuator->update();
    assert(next.isDone() && !actuator->isEnabled());
    hostUseRealMillis();
}

static void testPumpLifecycle()
{
    hostSetMillis(500);
    Hydruino controller;
    controller.init(Hydro_SystemMode_Recycling, Hydro_MeasurementMode_Metric);
    auto source = controller.addFluidReservoir(Hydro_ReservoirType_FreshWater, 100.0f, false);
    auto destination = controller.addFeedWaterReservoir(100.0f, false);
    auto pump = controller.addWaterPumpRelay(6);
    assert(source && destination && pump);
    source->setVolumeUnits(Hydro_UnitsType_LiqVolume_Liters);
    destination->setVolumeUnits(Hydro_UnitsType_LiqVolume_Liters);
    pump->setFlowRateUnits(Hydro_UnitsType_LiqFlowRate_LitersPerMin);
    pump->setContinuousFlowRate(HydroSingleMeasurement(60.0f, Hydro_UnitsType_LiqFlowRate_LitersPerMin));
    pump->setSourceReservoir(source);
    pump->setDestinationReservoir(destination);
    pump->setEnableMode(Hydro_EnableMode_Lowest);
    source->getWaterVolumeSensorAttachment().setMeasurement(50.0f, Hydro_UnitsType_LiqVolume_Liters);
    destination->getWaterVolumeSensorAttachment().setMeasurement(10.0f, Hydro_UnitsType_LiqVolume_Liters);
    assert(pump->canPump(2.0f, Hydro_UnitsType_LiqVolume_Liters));
    assert(!source->isEmpty() && !source->isFilled());
    auto planned = pump->pump(2.0f, Hydro_UnitsType_LiqVolume_Liters);
    assert(planned.getTimeLeft() == 2000);
    planned.unset();
    // A residual below the library's equality tolerance is a zero-dose request.
    auto noDose = pump->pump(FLT_EPSILON * 0.5f, Hydro_UnitsType_LiqVolume_Liters);
    pump->update();
    assert(!noDose.isValid() && !pump->isEnabled());
    auto checkVolume = [&](float transferred) {
        float src = source->getWaterVolumeSensorAttachment().getMeasurementValue();
        float dst = destination->getWaterVolumeSensorAttachment().getMeasurementValue();
        assert(std::isfinite(src) && std::isfinite(dst));
        assert(std::fabs(src - (50.0f - transferred)) < 0.001f);
        assert(std::fabs(dst - (10.0f + transferred)) < 0.001f);
    };
    auto start = [&]() { return pump->enableActuator(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1, true); };
    auto handle = start();
    pump->update();
    assert(pump->isEnabled());
    hostAdvanceMillis(300);
    pump->update();
    handle.unset();
    pump->update();
    assert(!pump->isEnabled());
    checkVolume(0.300f);
    hostAdvanceMillis(600);
    pump->update();
    checkVolume(0.300f);

    handle = start();
    pump->update();
    hostAdvanceMillis(20);
    // A zero-intensity request wins arbitration while the original handle remains.
    auto stop = pump->enableActuator(Hydro_DirectionMode_Stop, 0.0f, (millis_t)-1, true);
    pump->update();
    assert(!pump->isEnabled() && !stop.isActive());
    checkVolume(0.320f);
    hostAdvanceMillis(500);
    pump->update();
    checkVolume(0.320f);
    stop.unset();
    pump->update();
    assert(pump->isEnabled());
    hostAdvanceMillis(10);
    handle.unset();
    pump->update();
    checkVolume(0.330f);

    // Start before the 32-bit wrap, stop after it.
    hostSetMillis(UINT32_MAX - 99);
    handle = start();
    pump->update();
    hostAdvanceMillis(100); // exact zero
    pump->update();
    hostAdvanceMillis(30);
    handle.unset();
    pump->update();
    checkVolume(0.460f);

    // Start at timestamp zero and stop within the normal sampling interval.
    hostSetMillis(0);
    handle = start();
    pump->update();
    hostAdvanceMillis(20);
    handle.unset();
    pump->update();
    checkVolume(0.480f);

    // Suspension must settle actual pumped volume before stopping the output.
    controller.launch();
    handle = start();
    pump->update();
    hostAdvanceMillis(250);
    controller.suspend();
    assert(handle.isDone() && !pump->isEnabled());
    checkVolume(0.730f);
    hostAdvanceMillis(300);
    controller.launch();
    pump->update();
    assert(!pump->isEnabled());
    checkVolume(0.730f);

    pump->setContinuousFlowRate(HydroSingleMeasurement(0.0f, Hydro_UnitsType_LiqFlowRate_LitersPerMin));
    handle = start();
    pump->update();
    hostAdvanceMillis(300);
    handle.unset();
    pump->update();
    hostAdvanceMillis(300);
    pump->update();
    checkVolume(0.730f);
    hostUseRealMillis();
}

static void testMeasurementTimeout()
{
    struct BusySensor : public HydroBinarySensor {
        BusySensor() : HydroBinarySensor(Hydro_SensorType_WaterLevel, 0, HydroDigitalPin(4, Hydro_PinMode_Digital_Input, false)) { _isTakingMeasure = true; }
    } sensor;
    hostSetMillis(UINT32_MAX - 1);
    // yield() advances by 2 ms, deliberately missing the 3 ms deadline.
    sensor.yieldForMeasurement(3);
    assert(millis() == 2);
    hostUseRealMillis();
}

// Normal runtime regression: a running load must retain its rail allocation.
static void testRailSchedulingAndRates()
{
    hostSetMillis(500);
    Hydruino controller;
    controller.init();
    auto a = controller.addGrowLightsRelay(5);
    auto b = controller.addGrowLightsRelay(6);
    auto simple = controller.addSimplePowerRail(Hydro_RailType_DC12V, 1);
    auto regulated = controller.addRegulatedPowerRail(Hydro_RailType_DC12V, 100.0f);
    assert(a && b && simple && regulated);
    a->setParentRail(simple);
    b->setParentRail(simple);
    a->setEnableMode(Hydro_EnableMode_InOrder);
    b->setEnableMode(Hydro_EnableMode_InOrder);
    auto first = a->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100);
    auto second = b->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100);
    for (int i = 0; i < 5; ++i) {
        a->update(); b->update();
        assert(a->isEnabled() && !b->isEnabled() && simple->getActiveCount() == 1);
        hostAdvanceMillis(20);
    }
    a->update(); b->update();
    assert(!a->isEnabled() && b->isEnabled() && simple->getActiveCount() == 1);
    second.unset(); b->update();
    assert(simple->getActiveCount() == 0);

    a->setContinuousPowerUsage(HydroSingleMeasurement(60.0f, Hydro_UnitsType_Power_Wattage));
    b->setContinuousPowerUsage(HydroSingleMeasurement(60.0f, Hydro_UnitsType_Power_Wattage));
    regulated->setPowerUnits(Hydro_UnitsType_Power_Wattage);
    a->setParentRail(regulated);
    b->setParentRail(regulated);
    first = a->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100);
    second = b->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100);
    for (int i = 0; i < 5; ++i) {
        a->update(); b->update();
        assert(a->isEnabled() && !b->isEnabled());
        assert(regulated->getCapacity() > 0.5f && regulated->getCapacity() < 1.0f);
        hostAdvanceMillis(20);
    }
    a->update(); b->update();
    assert(!a->isEnabled() && b->isEnabled());
    second.unset(); b->update();

    HydroActuatorAttachment attachment(nullptr);
    attachment.setObject(a);
    attachment.setRateMultiplier(0.5f);
    attachment.setupActivation(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1);
    assert(attachment.getTimeLeft() == (millis_t)-1);
    attachment.setupActivation(Hydro_DirectionMode_Forward, 1.0f, 100);
    assert(attachment.getTimeLeft() == 50);
    attachment.enableActivation();
    a->update();
    assert(a->isEnabled());
    hostAdvanceMillis(50);
    a->update();
    assert(!a->isEnabled());

    attachment.setupActivation(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1);
    attachment.enableActivation(); a->update();
    assert(a->isEnabled());
    attachment.setObject(b);
    a->update();
    assert(!a->isEnabled());
    attachment.enableActivation(); b->update();
    assert(b->isEnabled());
    // A negligible residual from rate calculations is effectively zero,
    // including for an unlimited binary activation.
    attachment.setRateMultiplier(FLT_EPSILON * 0.5f);
    b->update();
    assert(!b->isEnabled() && attachment.getTimeLeft() == 0);
    attachment.setRateMultiplier(0.5f);
    attachment.enableActivation(); b->update();
    assert(b->isEnabled());
    attachment.setRateMultiplier(0.0f);
    b->update();
    assert(!b->isEnabled());

    auto running = a->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1);
    a->update();
    assert(a->isEnabled());
    running = HydroActivation(Hydro_DirectionMode_Stop, 0.0f, 50, Hydro_ActivationFlags_None);
    a->update();
    assert(!a->isEnabled());
    hostAdvanceMillis(50); a->update();
    assert(running.isDone());

    hostUseRealMillis();
}

// Suspending and editing a populated system must release its output allocations.
static void testControllerLifecycle()
{
    hostSetMillis(500);
    Hydruino controller;
    controller.init();
    controller.launch();
    auto a = controller.addGrowLightsRelay(5);
    auto b = controller.addGrowLightsRelay(6);
    auto rail = controller.addSimplePowerRail(Hydro_RailType_DC12V, 1);
    assert(a && b && rail);
    a->setParentRail(rail);
    b->setParentRail(rail);
    a->setEnableMode(Hydro_EnableMode_InOrder);
    b->setEnableMode(Hydro_EnableMode_InOrder);

    auto active = a->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100);
    auto queued = b->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100);
    a->update();
    b->update();
    assert(a->isEnabled() && !b->isEnabled() && rail->getActiveCount() == 1);

    hostAdvanceMillis(30);
    controller.suspend();
    assert(!controller.inOperationalMode());
    assert(!a->isEnabled() && !b->isEnabled() && rail->getActiveCount() == 0);
    assert(active.isDone() && !active.isActive() && active.getTimeActive() == 30);
    assert(queued.isDone() && !queued.isActive() && queued.getTimeActive() == 0);
    hostAdvanceMillis(1000);
    controller.launch();
    a->update();
    b->update();
    assert(!a->isEnabled() && !b->isEnabled());

    // Unregister a running actuator while a second actuator is waiting for the rail.
    active = a->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, (millis_t)-1);
    queued = b->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 100);
    a->update();
    b->update();
    assert(a->isEnabled() && !b->isEnabled());
    hostAdvanceMillis(20);
    assert(controller.unregisterObject(a));
    assert(!controller.objectById(a->getId()));
    assert(!a->isEnabled() && !active.isActive());
    b->update();
    assert(b->isEnabled() && rail->getActiveCount() == 1);
    hostAdvanceMillis(100);
    b->update();
    assert(!b->isEnabled() && rail->getActiveCount() == 0);

    // The same configured actuator can be registered again without resuming
    // the cancelled request or retaining an old rail allocation.
    assert(controller.registerObject(a));
    a->update();
    assert(!a->isEnabled());
    auto restarted = a->HydroActuator::enableActuator(Hydro_DirectionMode_Forward, 1.0f, 50);
    a->update();
    assert(a->isEnabled() && restarted.isActive());
    hostAdvanceMillis(50);
    a->update();
    assert(!a->isEnabled());
    // Replace the hardware in its original logical slot while retaining the
    // old object reference for inspection. An explicit rebind must select the
    // replacement, not just compare the two logical keys.
    HydroActuatorAttachment attachment;
    attachment.setObject(a);
    assert(controller.unregisterObject(a));
    auto replacement = controller.addGrowLightsRelay(9);
    assert(replacement && replacement->getKey() == a->getKey());
    replacement->setEnableMode(Hydro_EnableMode_InOrder);
    attachment.setObject(replacement);
    assert(attachment.getObject().get() == replacement.get());
    attachment.setupActivation(Hydro_DirectionMode_Forward, 1.0f, 50);
    attachment.enableActivation();
    replacement->update();
    assert(replacement->isEnabled() && !a->isEnabled());
    hostAdvanceMillis(50);
    replacement->update();
    assert(!replacement->isEnabled());

    controller.suspend();
    hostUseRealMillis();
}

int main()
{
    testControllerLifecycle();
    testRailSchedulingAndRates();
    testActivationAccounting();
    testPumpLifecycle();
    testMeasurementTimeout();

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

    std::cout << "PASS Hydruino hardware" << std::endl;
    return 0;
}
