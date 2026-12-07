import {mockEnvelope, metric} from '../mock.mjs';

// Worker-shaped test values for all eight outlets and the mixer. No command peer or physics.
export function driveEnvelope(sequence, position='closed', tripped=false) {
  const envelope=mockEnvelope(sequence);
  for(const device of envelope.snapshot.equipment){
    const m=device.metrics;
    if(device.kind==='mixer'){
      Object.assign(m,{
        rpm_target:metric(15,'rpm'), rpm_applied:metric(tripped?0:7.2,'rpm'),
        motor_power:metric(tripped?0:21.67891,'W'), motor_torque:metric(3.125,'Nm'),
        contact_torque:metric(-1.234567,'Nm'), motor_energy:metric(55.875,'J'),
        motor_trip:metric(Number(tripped),'bool')
      });
      continue;
    }
    const state=device.id==='weigher'?position:'closed';
    device.valve_position=state;
    Object.assign(m,{
      valve_requested:metric(Number(state!=='closed' && state!=='closing'),'bool'),
      valve_applied:metric(Number(state!=='closed'),'bool'),
      valve_angle:metric(state==='open'?90:state==='closed'?0:34,'deg'),
      valve_power:metric(state==='opening'?12.375:0,'W'), valve_torque:metric(1.25,'Nm'),
      valve_energy:metric(6.1256789,'J')
    });
    if(device.kind==='weigher')m.load_cell=metric(.0375,'kg');
    if(device.kind==='supplier'){
      Object.assign(m,{
        target:metric(0.1,'kg'), final:metric(null,'kg','','unknown'), initial_particles:metric(2000,'particles'),
        connector_mass:metric(0,'kg'), connector_particles:metric(0,'particles'),
        purge_requested:metric(0,'bool'), purge_applied:metric(0,'bool'),
        purge_pressure_requested:metric(0,'Pa(g)'), purge_pressure_applied:metric(0,'Pa(g)'), purge_flow:metric(0,'m3/s')
      });
    }
  }
  return envelope;
}
