"""Cross-check x86 HAL lifetime against the modeled GGTT, including failed
writes with delayed visibility. No real DirectX runtime, MMIO or device."""
import unittest
from test_driver import OUT
from test_hal import LOST
from test_d3dhal import STATES, TRI
from test_buffers import Buffers, BIND, DRAW

ACTIVE,FROZEN,CLOSED=1,2,3
class Device(Buffers):
    def table(self):
        assert self.control(13)
        state,count,writes,flushes,steps,bad,idle,posts=self.get(OUT,8)
        assert steps and not bad
        return state,count,writes,flushes,idle,posts
    def fail_at(self,n):
        assert self.control(14,n)
    def foreign(self,index):
        assert self.control(15,index)
    def disable_once(self):
        self.call(self.disable,self.pdev)

class Residency(unittest.TestCase):
    def test_dma_subset(self):
        d=Device()
        # Receipts, two rings, two status pages. No surface yet.
        assert d.table()==(ACTIVE,5,5,5,1,0)
        c,_,_=d.create_pair()
        # 64x64 RT plus one sampler cache line (five pages). The VB and IB do not add visible mappings.
        assert d.table()==(ACTIVE,6,10,6,1,0)
        assert d.draw(c,STATES+BIND+DRAW,b'')==(0,0)
        assert d.table()==(ACTIVE,7,13,7,0,1)
        assert not d.release(1) and not d.release(2)
        assert d.table()==(ACTIVE,7,13,7,0,1)
        assert not d.step()
        assert d.table()==(ACTIVE,6,16,8,1,1)
        assert not d.end_context(c) and not d.destroy(0)
        assert d.table()==(ACTIVE,5,21,9,1,1)
        d.close()
    def test_no_tail_on_foreign_pte(self):
        for render in (False,True):
            d=Device()
            c=d.new()
            d.foreign(0)
            if render:
                assert d.draw(c,STATES+TRI)[0]==LOST
            else:
                assert d.blt(0,(2,2,4,4))==LOST
            prior=d.table()
            assert prior[0]==FROZEN and prior[-1]==0
            d.disable_once()
            assert d.stats()[0]==1 and d.table()==prior
            d.foreign(0)  # the test owner restores its exact translation
            d.close()
            assert d.table()[:2]==(CLOSED,0) and d.table()[-1]==0
    def test_unpublished_allocation(self):
        d=Device()
        d.fail_at(10)  # idle, 7 PTE/guard reads, lease check, first PTE store
        assert d.create(0)==LOST
        assert d.table()==(FROZEN,6,6,5,1,0)
        assert d.stats()==(1,0,0,0,1,1) # backing retained, no DD object
        d.fail_at(1)
        d.disable_once()
        assert d.stats()==(1,0,0,0,1,0)
        d.close()
        assert d.table()[:2]==(CLOSED,0)
    def test_batch_admission_and_retirement(self):
        for before in (True,False):
            d=Device()
            c=d.new()
            if before: d.fail_at(8) # staged 3-page batch, first store
            hr,_=d.draw(c,STATES+TRI)
            if before:
                assert hr==LOST and d.summary()==(0,1,0)
            else:
                assert hr==0
                d.fail_at(8)
                assert d.step()==LOST and d.summary()==(1,1,1)
            assert d.table()[:2]==(FROZEN,7) and d.table()[-1]==int(not before)
            d.control(4,6)
            d.disable_once()
            assert d.stats()[0]==1 and d.summary()[1]==1
            d.control(4)
            d.close()
            assert d.summary()[1:]==(0,0) and d.table()[:2]==(CLOSED,0)
    def test_failed_release_retry(self):
        for fault in (16,17,18,19,20):
            d=Device()
            if fault==19:
                d.control(4,fault)
                assert d.create(0)==LOST and not d.stats()[3]
            elif fault==18:
                c=d.new()
                assert d.draw(c,STATES+TRI)==(0,0)
                d.control(4,fault)
                assert d.step()==LOST and d.summary()[1:]==(1,1)
            else:
                assert not d.create(0)
                if fault==16: assert not d.lock(0)[0]
                d.control(4,fault)
                if fault==16: assert d.unlock(0)==LOST
                if fault==17: assert d.destroy(0)==LOST
                if fault==20: assert d.lock(0)[0]==LOST
            assert d.status(0)==LOST
            for _ in range(2):
                d.disable_once()
                assert d.stats()[:2]==(1,int(fault in (16,20)))
                assert d.stats()[4:]==(1,0)
                if fault==18: assert d.summary()[1:]==(1,1)
            d.control(4,0)
            d.close()
            assert d.summary()[1:]==(0,0) and d.table()[:2]==(CLOSED,0)

    def test_failed_surface_revoke(self):
        d=Device()
        assert not d.create(0)
        d.fail_at(10)
        assert d.destroy(0)==LOST and d.stats()[0]==1
        assert d.table()==(FROZEN,6,11,6,1,0)
        d.close()
        assert d.table()[:2]==(CLOSED,0)

if __name__=='__main__': unittest.main(verbosity=2)
