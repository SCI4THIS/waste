/* WASTE does not expose process attachment or a host attach socket. */
package sun.tools.attach;

import com.sun.tools.attach.AttachNotSupportedException;
import com.sun.tools.attach.VirtualMachine;
import com.sun.tools.attach.VirtualMachineDescriptor;
import com.sun.tools.attach.spi.AttachProvider;
import java.io.IOException;
import java.util.List;

public class AttachProviderImpl extends AttachProvider {

    public AttachProviderImpl() {}

    @Override
    public String name() {
        return "waste";
    }

    @Override
    public String type() {
        return "unsupported";
    }

    @Override
    public VirtualMachine attachVirtualMachine(String id)
            throws AttachNotSupportedException {
        throw new AttachNotSupportedException("WASTE does not provide process attachment");
    }

    @Override
    public VirtualMachine attachVirtualMachine(VirtualMachineDescriptor descriptor)
            throws AttachNotSupportedException {
        throw new AttachNotSupportedException("WASTE does not provide process attachment");
    }

    @Override
    public List<VirtualMachineDescriptor> listVirtualMachines() {
        return List.of();
    }
}
