/* SPDX-License-Identifier: BSD-2-Clause-Patent */
// Use a mapper belonging to the actual Thor DWC3 provider. Lookup is bounded
// and never waits for an absent service. Keep a successful mapping for the
// controller lifetime, including an uncertain teardown.
static IOMapper *copyThorUsbMapper() {
    OSDictionary *matching = IOService::serviceMatching("IOService");
    if (!matching) return nullptr;
    OSIterator *services = IOService::getMatchingServices(matching);
    matching->release();
    if (!services) return nullptr;
    IOMapper *result = nullptr;
    while (auto object = services->getNextObject()) {
        auto provider = OSDynamicCast(IOService, object);
        if (!provider || !provider->getDeviceMemoryCount()) continue;
        auto regs = provider->getDeviceMemoryWithIndex(0);
        if (!regs || regs->getPhysicalAddress() != 0x0a600000 || regs->getLength() < 0xd93c) continue;
        OSObject *parent = provider->copyProperty("iommu-parent");
        if (!parent) continue;
        result = OSDynamicCast(IOMapper, parent);
        if (result) { result->retain(); parent->release(); break; }
        auto id = OSDynamicCast(OSData, parent);
        if (id && id->getLength() == sizeof(uint32_t)) {
            const OSSymbol *key = OSSymbol::withCStringNoCopy("IOMapperID");
            OSDictionary *props = key ? IOService::propertyMatching(key, id) : nullptr;
            if (key) key->release();
            if (props) {
                IOService *match = IOService::copyMatchingService(props);
                props->release();
                if (match) {
                    result = OSDynamicCast(IOMapper, match);
                    if (!result) match->release();
                }
            }
        }
        parent->release();
        if (result) break;
    }
    services->release();
    return result;
}
static bool mapThorUsbDma(uint64_t cpuBase, uint64_t &deviceBase) {
    auto mapper = copyThorUsbMapper();
    if (!mapper) { IOLog("ThorUSB: no registered DMA mapper for the DWC3 provider\n"); return false; }
    IOMemoryDescriptor *memory = IOMemoryDescriptor::withPhysicalAddress(cpuBase, DmaBytes, kIODirectionInOut);
    IODMACommand *command = IODMACommand::withSpecification(kIODMACommandOutputHost64, 32, DmaBytes,
                        IODMACommand::kMapped, DmaBytes, 4096, mapper);
    mapper->release();
    if (!memory || !command) {
        if (memory) memory->release();
        if (command) command->release();
        return false;
    }
    auto rc = command->setMemoryDescriptor(memory);
    memory->release();
    IODMACommand::Segment64 segment{};
    UInt64 offset = 0;
    UInt32 count = 1;
    if (rc != kIOReturnSuccess) { command->release(); return false; }
    rc = command->gen64IOVMSegments(&offset, &segment, &count);
    if (rc != kIOReturnSuccess || count != 1 || offset != DmaBytes ||
        segment.fLength != DmaBytes || !segment.fIOVMAddr || (segment.fIOVMAddr & 4095) ||
        segment.fIOVMAddr > (1ULL << 32) - DmaBytes) {
        command->clearMemoryDescriptor(); command->release(); return false;
    }
    static IODMACommand *activeCommand;
    activeCommand = command;
    (void)activeCommand;
    deviceBase = segment.fIOVMAddr;
    return true;
}
