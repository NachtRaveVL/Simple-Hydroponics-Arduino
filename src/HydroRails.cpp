/*  Hydruino: Simple automation controller for hydroponic grow systems.
    Copyright (C) 2022-2023 NachtRaveVL     <nachtravevl@gmail.com>
    Hydruino Power Rails 
*/

#include "Hydruino.h"

HydroRail *newRailObjectFromData(const HydroRailData *dataIn)
{
    if (dataIn && !isValidType(dataIn->id.object.idType)) return nullptr;
    HYDRO_SOFT_ASSERT(dataIn && dataIn->isObjectData(), SFP(HStr_Err_InvalidParameter));

    if (dataIn && dataIn->isObjectData()) {
        switch (dataIn->id.object.classType) {
            case (hid_t)HydroRail::Simple:
                return new HydroSimpleRail((const HydroSimpleRailData *)dataIn);
            case (hid_t)HydroRail::Regulated:
                return new HydroRegulatedRail((const HydroRegulatedRailData *)dataIn);
            default: break;
        }
    }

    return nullptr;
}


HydroRail::HydroRail(Hydro_RailType railType, hposi_t railIndex, int classTypeIn)
    : HydroObject(HydroIdentity(railType, railIndex)), HydroPowerUnitsInterfaceStorage(defaultPowerUnits()),
      classType(static_cast<decltype(Simple)>(classTypeIn)), _limitState(Hydro_TriggerState_Undefined)
{
    allocateLinkages(HYDRO_RAILS_LINKS_BASESIZE);
}

HydroRail::HydroRail(const HydroRailData *dataIn)
    : HydroObject(dataIn), HydroPowerUnitsInterfaceStorage(definedUnitsElse(dataIn->powerUnits, defaultPowerUnits())),
      classType(static_cast<decltype(Simple)>(dataIn->id.object.classType)), _limitState(Hydro_TriggerState_Undefined)
{
    allocateLinkages(HYDRO_RAILS_LINKS_BASESIZE);
}

HydroRail::~HydroRail()
{
    if (_links) {
        auto actuators = linksFilterActuators(getLinkages());
        for (auto iter = actuators.begin(); iter != actuators.end(); ++iter) { removeLinkage(*iter); }
    }
}

void HydroRail::update()
{
    HydroObject::update();

    handleLimit(triggerStateFromBool(getCapacity(true) >= 1.0f - FLT_EPSILON));
}

bool HydroRail::addLinkage(HydroObject *object)
{
    const bool alreadyLinked = hasLinkage(object);
    if (HydroObject::addLinkage(object)) {
        if (!alreadyLinked && object->isActuatorType()) {
            HYDRO_HARD_ASSERT(isSimpleClass() || isRegulatedClass(), HStr_Err_OperationFailure);
            if (isSimpleClass()) {
                auto methodSlot = MethodSlot<HydroSimpleRail, HydroActuator *>((HydroSimpleRail *)this, &HydroSimpleRail::handleActivation);
                ((HydroActuator *)object)->getActivationSignal().attach(methodSlot);
            } else if (isRegulatedClass()) {
                auto methodSlot = MethodSlot<HydroRegulatedRail, HydroActuator *>((HydroRegulatedRail *)this, &HydroRegulatedRail::handleActivation);
                ((HydroActuator *)object)->getActivationSignal().attach(methodSlot);
            }
        }
        return true;
    }
    return false;
}

bool HydroRail::removeLinkage(HydroObject *object)
{
    if (HydroObject::removeLinkage(object)) {
        if (!hasLinkage(object) && object->isActuatorType()) {
            HYDRO_HARD_ASSERT(isSimpleClass() || isRegulatedClass(), HStr_Err_OperationFailure);
            if (isSimpleClass()) {
                auto methodSlot = MethodSlot<HydroSimpleRail, HydroActuator *>((HydroSimpleRail *)this, &HydroSimpleRail::handleActivation);
                ((HydroActuator *)object)->getActivationSignal().detach(methodSlot);
            } else if (isRegulatedClass()) {
                auto methodSlot = MethodSlot<HydroRegulatedRail, HydroActuator *>((HydroRegulatedRail *)this, &HydroRegulatedRail::handleActivation);
                ((HydroActuator *)object)->getActivationSignal().detach(methodSlot);
            }
        }
        return true;
    }
    return false;
}

Signal<HydroRail *, HYDRO_RAIL_SIGNAL_SLOTS> &HydroRail::getCapacitySignal()
{
    return _capacitySignal;
}

HydroData *HydroRail::allocateData() const
{
    return _allocateDataForObjType((int8_t)_id.type, (int8_t)classType);
}

void HydroRail::saveToData(HydroData *dataOut)
{
    HydroObject::saveToData(dataOut);

    dataOut->id.object.classType = (int8_t)classType;

    ((HydroRailData *)dataOut)->powerUnits = _powerUnits;
}

void HydroRail::handleLimit(Hydro_TriggerState limitState)
{
    if (limitState == Hydro_TriggerState_Disabled || limitState == Hydro_TriggerState_Undefined) { return; }

    if (_limitState != limitState) {
        _limitState = limitState;

        if (_limitState == Hydro_TriggerState_NotTriggered) {
            #ifdef HYDRO_USE_MULTITASKING
                scheduleSignalFireOnce<HydroRail *>(getSharedPtr(), _capacitySignal, this);
            #else
                _capacitySignal.fire(this);
            #endif
        }
    }
}


HydroSimpleRail::HydroSimpleRail(Hydro_RailType railType, hposi_t railIndex, int maxActiveAtOnce, int classType)
    : HydroRail(railType, railIndex, classType), _activeCount(0), _maxActiveAtOnce(maxActiveAtOnce)
{ ; }

HydroSimpleRail::HydroSimpleRail(const HydroSimpleRailData *dataIn)
    : HydroRail(dataIn), _activeCount(0), _maxActiveAtOnce(dataIn->maxActiveAtOnce)
{ ; }

bool HydroSimpleRail::canActivate(HydroActuator *actuator)
{
    const int count = getActiveCount();
    if (_maxActiveAtOnce <= 0) { return false; }
    return actuator && actuator->isEnabled() && hasLinkage(actuator)
        ? count <= _maxActiveAtOnce : count < _maxActiveAtOnce;
}

float HydroSimpleRail::getCapacity(bool poll)
{
    (void)poll;
    return _maxActiveAtOnce > 0 ? getActiveCount() / (float)_maxActiveAtOnce : 1.0f;
}

int HydroSimpleRail::getActiveCount()
{
    int count = 0;
    auto links = getLinkages();
    for (int i = 0; links.second && i < links.first && links.second[i].first; ++i) {
        auto object = links.second[i].first;
        if (object->isActuatorType() && static_cast<HydroActuator *>(object)->isEnabled()) { ++count; }
    }
    return count;
}

void HydroSimpleRail::setPowerUnits(Hydro_UnitsType powerUnits)
{
    if (_powerUnits != powerUnits) {
        _powerUnits = powerUnits;
    }
}

void HydroSimpleRail::saveToData(HydroData *dataOut)
{
    HydroRail::saveToData(dataOut);

    ((HydroSimpleRailData *)dataOut)->maxActiveAtOnce = _maxActiveAtOnce;
}

void HydroSimpleRail::handleActivation(HydroActuator *actuator)
{
    (void)actuator;
    const int activeCountBefore = _activeCount;
    _activeCount = getActiveCount();

    if (_activeCount < activeCountBefore) {
        #ifdef HYDRO_USE_MULTITASKING
            scheduleSignalFireOnce<HydroRail *>(getSharedPtr(), _capacitySignal, this);
        #else
            _capacitySignal.fire(this);
        #endif
    }
}


HydroRegulatedRail::HydroRegulatedRail(Hydro_RailType railType, hposi_t railIndex, float maxPower, int classType)
    : HydroRail(railType, railIndex, classType), _maxPower(maxPower), _powerUsage(this), _limitTrigger(this)
{
    _powerUsage.setMeasurementUnits(getPowerUnits(), getRailVoltage());
    _powerUsage.setHandleMethod(&HydroRegulatedRail::handlePower, this);

    _limitTrigger.setHandleMethod(&HydroRail::handleLimit, this);
}

HydroRegulatedRail::HydroRegulatedRail(const HydroRegulatedRailData *dataIn)
    : HydroRail(dataIn),
      _maxPower(dataIn->maxPower),
      _powerUsage(this), _limitTrigger(this)
{
    _powerUsage.setMeasurementUnits(getPowerUnits(), getRailVoltage());
    _powerUsage.setHandleMethod(&HydroRegulatedRail::handlePower, this);
    _powerUsage.initObject(dataIn->powerSensor);

    _limitTrigger.setHandleMethod(&HydroRail::handleLimit, this);
    _limitTrigger.setObject(newTriggerObjectFromSubData(&(dataIn->limitTrigger)));
    HYDRO_SOFT_ASSERT(_limitTrigger, SFP(HStr_Err_AllocationFailure));
}

void HydroRegulatedRail::update()
{
    HydroRail::update();

    _powerUsage.updateIfNeeded(true);

    _limitTrigger.updateIfNeeded();
}

SharedPtr<HydroObjInterface> HydroRegulatedRail::getSharedPtrFor(const HydroObjInterface *obj) const
{
    return obj->getKey() == _limitTrigger.getKey() ? _limitTrigger.getSharedPtrFor(obj) :
           HydroObject::getSharedPtrFor(obj);
}

bool HydroRegulatedRail::canActivate(HydroActuator *actuator)
{
    if (!actuator || _limitTrigger.isTriggered() || (!isfinite(_maxPower) || _maxPower < 0.0f || isFPEqual(_maxPower, 0.0f))) { return false; }
    float power = getCurrentPowerUsage(true);
    if (!(actuator->isEnabled() && hasLinkage(actuator))) {
        power += actuator->getContinuousPowerUsage().asUnits(getPowerUnits(), getRailVoltage()).value;
    }
    return power < (HYDRO_RAILS_FRACTION_SATURATED * _maxPower) - FLT_EPSILON;
}

float HydroRegulatedRail::getCapacity(bool poll)
{
    if (_limitTrigger.isTriggered(poll) || (!isfinite(_maxPower) || _maxPower < 0.0f || isFPEqual(_maxPower, 0.0f))) { return 1.0f; }
    return getCurrentPowerUsage(poll) / (HYDRO_RAILS_FRACTION_SATURATED * _maxPower);
}

float HydroRegulatedRail::getCurrentPowerUsage(bool poll)
{
    if (_powerUsage.isSet()) { return _powerUsage.getMeasurementValue(poll); }
    float power = 0.0f;
    auto links = getLinkages();
    for (int i = 0; links.second && i < links.first && links.second[i].first; ++i) {
        auto object = links.second[i].first;
        if (object->isActuatorType()) {
            auto actuator = static_cast<HydroActuator *>(object);
            if (actuator->isEnabled()) {
                power += actuator->getContinuousPowerUsage().asUnits(getPowerUnits(), getRailVoltage()).value;
            }
        }
    }
    return power;
}

void HydroRegulatedRail::setPowerUnits(Hydro_UnitsType powerUnits)
{
    if (_powerUnits != powerUnits) {
        _powerUnits = powerUnits;

        _powerUsage.setMeasurementUnits(getPowerUnits(), getRailVoltage());
        bumpRevisionIfNeeded();
    }
}

HydroSensorAttachment &HydroRegulatedRail::getPowerUsageSensorAttachment()
{
    return _powerUsage;
}

HydroTriggerAttachment &HydroRegulatedRail::getLimitTriggerAttachment()
{
    return _limitTrigger;
}

void HydroRegulatedRail::saveToData(HydroData *dataOut)
{
    HydroRail::saveToData(dataOut);

    ((HydroRegulatedRailData *)dataOut)->maxPower = roundForExport(_maxPower, 1);
    if (_powerUsage.isSet()) {
        strncpy(((HydroRegulatedRailData *)dataOut)->powerSensor, _powerUsage.getKeyString().c_str(), HYDRO_NAME_MAXSIZE);
    }
    if (_limitTrigger.isSet()) {
        _limitTrigger->saveToData(&(((HydroRegulatedRailData *)dataOut)->limitTrigger));
    }
}

void HydroRegulatedRail::handleActivation(HydroActuator *actuator)
{
    if (!_powerUsage.isSet() && actuator) {
        const bool enabled = actuator->isEnabled();
        auto powerUsage = getPowerUsageSensorAttachment().getMeasurement();
        powerUsage.value = getCurrentPowerUsage(false);
        powerUsage.units = getPowerUnits();
        getPowerUsageSensorAttachment().setMeasurement(powerUsage);

        if (!enabled) {
            #ifdef HYDRO_USE_MULTITASKING
                scheduleSignalFireOnce<HydroRail *>(getSharedPtr(), _capacitySignal, this);
            #else
                _capacitySignal.fire(this);
            #endif
        }
    }
}

void HydroRegulatedRail::handlePower(const HydroMeasurement *measurement)
{
    if (measurement && measurement->frame) {
        float capacityBefore = getCapacity();

        getPowerUsageSensorAttachment().setMeasurement(getAsSingleMeasurement(measurement, _powerUsage.getMeasurementRow(), _maxPower, getPowerUnits()));

        if (getCapacity() < capacityBefore - FLT_EPSILON) {
            #ifdef HYDRO_USE_MULTITASKING
                scheduleSignalFireOnce<HydroRail *>(getSharedPtr(), _capacitySignal, this);
            #else
                _capacitySignal.fire(this);
            #endif
        }
    }
}


HydroRailData::HydroRailData()
    : HydroObjectData(), powerUnits(Hydro_UnitsType_Undefined)
{
    _size = sizeof(*this);
}

void HydroRailData::toJSONObject(JsonObject &objectOut) const
{
    HydroObjectData::toJSONObject(objectOut);

    if (powerUnits != Hydro_UnitsType_Undefined) { objectOut[SFP(HStr_Key_PowerUnits)] = unitsTypeToSymbol(powerUnits); }
}

void HydroRailData::fromJSONObject(JsonObjectConst &objectIn)
{
    HydroObjectData::fromJSONObject(objectIn);

    powerUnits = unitsTypeFromSymbol(objectIn[SFP(HStr_Key_PowerUnits)]);
}

HydroSimpleRailData::HydroSimpleRailData()
    : HydroRailData(), maxActiveAtOnce(2)
{
    _size = sizeof(*this);
}

void HydroSimpleRailData::toJSONObject(JsonObject &objectOut) const
{
    HydroRailData::toJSONObject(objectOut);

    if (maxActiveAtOnce != 2) { objectOut[SFP(HStr_Key_MaxActiveAtOnce)] = maxActiveAtOnce; }
}

void HydroSimpleRailData::fromJSONObject(JsonObjectConst &objectIn)
{
    HydroRailData::fromJSONObject(objectIn);

    maxActiveAtOnce = objectIn[SFP(HStr_Key_MaxActiveAtOnce)] | maxActiveAtOnce;
}

HydroRegulatedRailData::HydroRegulatedRailData()
    : HydroRailData(), maxPower(0), powerSensor{0}, limitTrigger()
{
    _size = sizeof(*this);
}

void HydroRegulatedRailData::toJSONObject(JsonObject &objectOut) const
{
    HydroRailData::toJSONObject(objectOut);

    objectOut[SFP(HStr_Key_MaxPower)] = maxPower;
    if (powerSensor[0]) { objectOut[SFP(HStr_Key_PowerSensor)] = charsToString(powerSensor, HYDRO_NAME_MAXSIZE); }
    if (limitTrigger.isSet()) {
        JsonObject limitTriggerObj = objectOut.createNestedObject(SFP(HStr_Key_LimitTrigger));
        limitTrigger.toJSONObject(limitTriggerObj);
    }
}

void HydroRegulatedRailData::fromJSONObject(JsonObjectConst &objectIn)
{
    HydroRailData::fromJSONObject(objectIn);

    maxPower = objectIn[SFP(HStr_Key_MaxPower)] | maxPower;
    const char *powerSensorStr = objectIn[SFP(HStr_Key_PowerSensor)];
    if (powerSensorStr && powerSensorStr[0]) { strncpy(powerSensor, powerSensorStr, HYDRO_NAME_MAXSIZE); }
    JsonObjectConst limitTriggerObj = objectIn[SFP(HStr_Key_LimitTrigger)];
    if (!limitTriggerObj.isNull()) { limitTrigger.fromJSONObject(limitTriggerObj); }
}
